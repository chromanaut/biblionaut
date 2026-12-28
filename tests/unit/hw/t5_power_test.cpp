#include <driver/gpio.h>
#include <gtest/gtest.h>

#include <cstdint>

#include "core/light.h"
#include "core/power.h"
#include "idf_model.h"
#include "t5/light.h"
#include "t5/power.h"

// The T5's power port and its front light, compiled as the firmware compiles
// them with power management (idf_model.h), over a model of the gauge, the
// charger and the PWM.

namespace bn::hw {
namespace {

namespace idf = test::idf;

constexpr int kLight = GPIO_NUM_11;
constexpr std::uint8_t kGauge = 0x55;
constexpr std::uint8_t kCharger = 0x6B;
constexpr std::uint8_t kChargerStatus = 0x0B;
constexpr std::uint8_t kPowerGood = 0x04;

class T5PowerTest : public ::testing::Test {
 protected:
  void SetUp() override {
    idf::InT5() = true;
    idf::Hw().i2cRead = [this](std::uint8_t reg, std::uint8_t& value) {
      if (idf::I2cAddress() == kGauge) {
        // 3,800 mV, whichever of the gauge's values is read.
        value = reg % 2 == 0 ? 0xD8 : 0x0E;
        return true;
      }
      if (idf::I2cAddress() != kCharger || !chargerAnswers) {
        return false;
      }
      statusReadings += reg == kChargerStatus ? 1U : 0U;
      value = reg == kChargerStatus && usb ? kPowerGood : 0;
      return true;
    };
    ASSERT_TRUE(power.Start());
    // The port is one object for the whole program. After this long, it asks
    // the charger again.
    idf::WaitUs(10'000'000);
  }
  void TearDown() override {
    EXPECT_TRUE(power.SetMode(core::PowerMode::kAwake));
    idf::Hw() = {};
    idf::InT5() = false;
  }

 public:
  core::Power& power = T5Power();
  bool usb = false;
  bool chargerAnswers = true;
  unsigned statusReadings = 0;
};

TEST_F(T5PowerTest, ReportsTheWakeGestureOfTheSelectedBoard) {
  EXPECT_EQ(power.Controls().key, core::PowerKey::kWakeOnly);
  EXPECT_EQ(power.Controls().wake, core::WakeGesture::kHold);
}

TEST_F(T5PowerTest, ReportsWhatTheGaugeMeasures) {
  EXPECT_EQ(power.Battery().millivolts, 3800);
  EXPECT_EQ(power.Current().remainingMah, 3800);
}

TEST_F(T5PowerTest, SleepsLightlyAtFullSpeed) {
  ASSERT_TRUE(power.SetMode(core::PowerMode::kLightSleep));
  EXPECT_TRUE(idf::Power().lightSleep);
  EXPECT_EQ(idf::Power().slowestMhz, 240);
  EXPECT_EQ(idf::Power().fastestMhz, 240);
  ASSERT_TRUE(power.SetMode(core::PowerMode::kAwake));
  EXPECT_FALSE(idf::Power().lightSleep);
}

TEST_F(T5PowerTest, RefusesALoweredClockAndChangesNothing) {
  ASSERT_TRUE(power.SetMode(core::PowerMode::kLightSleep));
  EXPECT_FALSE(power.SetMode(core::PowerMode::kLowClock));
  EXPECT_TRUE(idf::Power().lightSleep);
  EXPECT_EQ(idf::Power().slowestMhz, 240);
}

TEST_F(T5PowerTest, RefusesToSleepOnAnotherBoard) {
  idf::InT5() = false;
  EXPECT_FALSE(power.SetMode(core::PowerMode::kLightSleep));
  EXPECT_FALSE(idf::Power().lightSleep);
  EXPECT_TRUE(power.SetMode(core::PowerMode::kAwake));
}

TEST_F(T5PowerTest, CountsEachLightSleepAndMarksTheChipAsAsleepOnlyDuringIt) {
  ASSERT_TRUE(power.SetMode(core::PowerMode::kLightSleep));
  const core::SleepStats before = power.Sleeping();
  idf::SleepLightly(28'000);
  EXPECT_TRUE(idf::WasMarkedAsleep());
  EXPECT_FALSE(idf::MarkedAsleep());
  // ESP-IDF reports an attempt in which the chip did not sleep as 0.
  idf::SleepLightly(0);
  const core::SleepStats after = power.Sleeping();
  EXPECT_EQ(after.sleeps - before.sleeps, 1U);
  EXPECT_EQ(after.asleepUs - before.asleepUs, 28'000U);
}

TEST_F(T5PowerTest, NoticesACableWithinAQuarterOfASecondHoweverOftenItIsAsked) {
  EXPECT_FALSE(power.ExternalPower());
  const unsigned once = statusReadings;
  usb = true;
  for (int turn = 0; turn < 8; ++turn) {
    EXPECT_FALSE(power.ExternalPower());
    idf::WaitUs(30'000);
  }
  EXPECT_EQ(statusReadings, once);
  idf::WaitUs(30'000);
  EXPECT_TRUE(power.ExternalPower());
  EXPECT_EQ(statusReadings, once + 1);
}

TEST_F(T5PowerTest, ConfirmsThatItIsOnItsBatteryOnlyFromAnAnswer) {
  EXPECT_TRUE(power.ConfirmOnBattery());
  usb = true;
  EXPECT_FALSE(power.ConfirmOnBattery());
  usb = false;
  chargerAnswers = false;
  EXPECT_FALSE(power.ConfirmOnBattery());
}

class T5LightTest : public ::testing::Test {
 protected:
  void SetUp() override {
    ASSERT_TRUE(StartT5Light(0));
    light = T5Light();
    ASSERT_NE(light, nullptr);
    light->Set(0);
  }
  void TearDown() override {
    idf::PwmAccepts() = true;
    light->Set(0);
  }

 public:
  core::Light* light = nullptr;
};

TEST_F(T5LightTest, GoesOnWhileTheChipSleeps) {
  light->Set(20);
  EXPECT_TRUE(idf::PwmGoesOnInSleep());
  light->Set(1000);
  EXPECT_TRUE(idf::PwmGoesOnInSleep());
  EXPECT_EQ(idf::AwakeHolds(), 0) << "the chip can sleep";
}

TEST_F(T5LightTest, LetsTheCrystalGoOffInSleepWhileItIsOff) {
  EXPECT_FALSE(idf::CrystalStaysOn());
  light->Set(1000);
  EXPECT_TRUE(idf::CrystalStaysOn());
  EXPECT_EQ(light->Toggle(), 0);
  EXPECT_FALSE(idf::CrystalStaysOn());
  EXPECT_EQ(light->Toggle(), 1000);
  EXPECT_TRUE(idf::PwmGoesOnInSleep());
  EXPECT_FALSE(idf::LowPowerPinsStayOn()) << "only the ESP32-S31 needs that";
}

TEST_F(T5LightTest, IsDarkBeforeItsPwmStops) {
  light->Set(1000);
  idf::WaitUs(10'000);
  ASSERT_GT(idf::PwmDuty(), 0U);
  light->Set(0);
  EXPECT_EQ(idf::PwmDuty(), 0U);
}

TEST_F(T5LightTest, LightsAgainAfterItWasOff) {
  light->Set(1000);
  light->Set(0);
  light->Set(500);
  idf::WaitUs(10'000);
  EXPECT_EQ(idf::PwmDuty(), 511U);
}

TEST_F(T5LightTest, HoldsItsPinThroughSleep) { EXPECT_TRUE(idf::KeptThroughSleep(kLight)); }

TEST_F(T5LightTest, KeepsItsPwmAfterAFailedChangeUntilItIsSwitchedOff) {
  light->Set(500);
  idf::PwmAccepts() = false;
  light->Set(0);
  EXPECT_EQ(light->Level(), 500);
  EXPECT_TRUE(idf::PwmGoesOnInSleep());

  idf::PwmAccepts() = true;
  light->Set(0);
  EXPECT_FALSE(idf::CrystalStaysOn());
}

}  // namespace
}  // namespace bn::hw
