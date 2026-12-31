#include <driver/gpio.h>
#include <gtest/gtest.h>

#include <cstdint>
#include <cstdlib>

#include "core/light.h"
#include "core/power.h"
#include "idf_model.h"
#include "metalio4plus/board.h"
#include "metalio4plus/input.h"
#include "metalio4plus/light.h"
#include "metalio4plus/power.h"

// The Metalio E-Ink 4 Plus's power port and its front light, compiled as the
// firmware compiles them with power management (idf_model.h), over a model of
// the gauge, the charger and the PWM.

namespace bn::hw {
namespace {

namespace idf = test::idf;

constexpr int kPinCool = GPIO_NUM_6;
constexpr int kPinWarm = GPIO_NUM_7;
constexpr int kCool = 0;
constexpr int kWarm = 1;
constexpr std::uint8_t kGauge = 0x55;
constexpr std::uint8_t kCharger = 0x6B;
constexpr std::uint8_t kChargerInputFlags = 0x1F;
constexpr std::uint8_t kNoInput = 0x80;

class Metalio4PlusPowerTest : public ::testing::Test {
 protected:
  void SetUp() override {
    idf::InMetalio4Plus() = true;
    // On its battery.
    idf::Hw().i2cRead = [](std::uint8_t reg, std::uint8_t& value) {
      if (idf::I2cAddress() == kGauge) {
        // 3,800 mV, whichever of the gauge's values is read.
        value = reg % 2 == 0 ? 0xD8 : 0x0E;
        return true;
      }
      value = reg == kChargerInputFlags ? kNoInput : 0;
      return idf::I2cAddress() == kCharger;
    };
    ASSERT_TRUE(power.Start());
  }
  void TearDown() override {
    EXPECT_TRUE(power.SetMode(core::PowerMode::kAwake));
    idf::Hw() = {};
    idf::InMetalio4Plus() = false;
  }

 public:
  core::Power& power = Metalio4PlusPower();
};

TEST_F(Metalio4PlusPowerTest, ReportsWhatTheGaugeMeasures) {
  EXPECT_EQ(power.Battery().millivolts, 3800);
  EXPECT_EQ(power.Current().remainingMah, 3800);
}

TEST_F(Metalio4PlusPowerTest, SleepsLightlyAtFullSpeed) {
  ASSERT_TRUE(power.SetMode(core::PowerMode::kLightSleep));
  EXPECT_TRUE(idf::Power().lightSleep);
  EXPECT_EQ(idf::Power().slowestMhz, 320);
  EXPECT_EQ(idf::Power().fastestMhz, 320);
  ASSERT_TRUE(power.SetMode(core::PowerMode::kAwake));
  EXPECT_FALSE(idf::Power().lightSleep);
}

TEST_F(Metalio4PlusPowerTest, RefusesALoweredClockAndChangesNothing) {
  ASSERT_TRUE(power.SetMode(core::PowerMode::kLightSleep));
  EXPECT_FALSE(power.SetMode(core::PowerMode::kLowClock));
  EXPECT_TRUE(idf::Power().lightSleep);
  EXPECT_EQ(idf::Power().slowestMhz, 320);
}

TEST_F(Metalio4PlusPowerTest, RefusesToSleepOnAnotherBoard) {
  idf::InMetalio4Plus() = false;
  EXPECT_FALSE(power.SetMode(core::PowerMode::kLightSleep));
  EXPECT_FALSE(idf::Power().lightSleep);
  EXPECT_TRUE(power.SetMode(core::PowerMode::kAwake));
}

TEST_F(Metalio4PlusPowerTest, CountsEachLightSleep) {
  ASSERT_TRUE(power.SetMode(core::PowerMode::kLightSleep));
  const core::SleepStats before = power.Sleeping();
  idf::SleepLightly(28'000);
  const core::SleepStats after = power.Sleeping();
  EXPECT_EQ(after.sleeps - before.sleeps, 1U);
  EXPECT_EQ(after.asleepUs - before.asleepUs, 28'000U);
}

// Sleep() does not return. Its first step on the board is to park it, and the
// park below ends the program with whether the chip could then sleep by itself.
TEST_F(Metalio4PlusPowerTest, KeepsTheChipFromSleepingByItselfOnceTheDeviceGoesToSleep) {
  // Runs the test again in a process of its own, without the tasks that other
  // tests have left.
  GTEST_FLAG_SET(death_test_style, "threadsafe");
  ASSERT_TRUE(power.SetMode(core::PowerMode::kLightSleep));
  EXPECT_EXIT(power.Sleep(), ::testing::ExitedWithCode(EXIT_SUCCESS), "");
}

class Metalio4PlusLightTest : public ::testing::Test {
 protected:
  void SetUp() override {
    idf::InMetalio4Plus() = true;
    ASSERT_TRUE(StartMetalio4PlusLight(/*fitted=*/true));
    light = Metalio4PlusLight();
    ASSERT_NE(light, nullptr);
    light->SetWarmth(core::kWarmthMost / 2);
    light->Set(0);
  }
  void TearDown() override {
    idf::PwmAccepts(kCool) = true;
    idf::PwmAccepts(kWarm) = true;
    light->Set(0);
    idf::InMetalio4Plus() = false;
  }

 public:
  core::Light* light = nullptr;
};

TEST_F(Metalio4PlusLightTest, GoesOnAtAnyWarmthWhileTheChipSleeps) {
  light->Set(500);
  EXPECT_TRUE(idf::PwmGoesOnInSleep());
  light->SetWarmth(0);
  EXPECT_TRUE(idf::PwmGoesOnInSleep());
  light->SetWarmth(core::kWarmthMost);
  EXPECT_TRUE(idf::PwmGoesOnInSleep());
  EXPECT_EQ(idf::AwakeHolds(), 0) << "the chip can sleep";
}

TEST_F(Metalio4PlusLightTest, LeavesNothingOnInSleepWhileItIsOff) {
  EXPECT_FALSE(idf::CrystalStaysOn());
  EXPECT_FALSE(idf::LowPowerPinsStayOn());
  light->SetWarmth(0);
  EXPECT_FALSE(idf::CrystalStaysOn()) << "the light is still off";
  light->Set(500);
  EXPECT_EQ(light->Toggle(), 0);
  EXPECT_FALSE(idf::CrystalStaysOn());
  EXPECT_FALSE(idf::LowPowerPinsStayOn());
  EXPECT_EQ(light->Toggle(), 500);
  EXPECT_TRUE(idf::PwmGoesOnInSleep());
}

TEST_F(Metalio4PlusLightTest, HasBothColorsDarkBeforeItsPwmStops) {
  light->Set(1000);
  idf::WaitUs(10'000);
  ASSERT_GT(idf::PwmDuty(kCool), 0U);
  ASSERT_GT(idf::PwmDuty(kWarm), 0U);
  light->Set(0);
  EXPECT_EQ(idf::PwmDuty(kCool), 0U);
  EXPECT_EQ(idf::PwmDuty(kWarm), 0U);
}

TEST_F(Metalio4PlusLightTest, LightsAgainAfterItWasOff) {
  light->Set(1000);
  light->Set(0);
  light->Set(1000);
  idf::WaitUs(10'000);
  EXPECT_EQ(idf::PwmDuty(kCool), 204U);
  EXPECT_EQ(idf::PwmDuty(kWarm), 204U);
}

TEST_F(Metalio4PlusLightTest, KeepsItsPwmWhileOneColorMayStillBeOn) {
  light->Set(500);
  idf::PwmAccepts(kWarm) = false;
  light->Set(0);
  EXPECT_TRUE(idf::PwmGoesOnInSleep());
  idf::PwmAccepts(kWarm) = true;
  light->Set(0);
  EXPECT_FALSE(idf::CrystalStaysOn());

  // The cool color goes on, and the warm one does not.
  idf::PwmAccepts(kWarm) = false;
  light->Set(500);
  EXPECT_EQ(light->Level(), 0);
  EXPECT_TRUE(idf::PwmGoesOnInSleep());
}

TEST_F(Metalio4PlusLightTest, HoldsItsPinsThroughSleep) {
  EXPECT_TRUE(idf::KeptThroughSleep(kPinCool));
  EXPECT_TRUE(idf::KeptThroughSleep(kPinWarm));
}

TEST_F(Metalio4PlusLightTest, LeavesNothingOnInTheDevicesOwnSleep) {
  light->Set(1000);
  idf::WaitUs(10'000);
  HoldMetalio4PlusLightLow();
  EXPECT_EQ(idf::PwmDuty(kCool), 0U);
  EXPECT_EQ(idf::PwmDuty(kWarm), 0U);
  EXPECT_FALSE(idf::CrystalStaysOn());
  EXPECT_FALSE(idf::LowPowerPinsStayOn());
}

TEST(Metalio4PlusWithoutALight, ReportsNoLightAndDrivesItsPinsLow) {
  idf::InMetalio4Plus() = true;
  // As a restart leaves the port, whatever tests ran before this one.
  HoldMetalio4PlusLightLow();
  gpio_set_level(GPIO_NUM_6, 1);
  gpio_set_level(GPIO_NUM_7, 1);
  int lowered = 0;
  idf::Hw().pinChanged = [&lowered](int pin, bool high) { lowered += !high && (pin == kPinCool || pin == kPinWarm); };
  EXPECT_FALSE(StartMetalio4PlusLight(/*fitted=*/false));
  EXPECT_EQ(Metalio4PlusLight(), nullptr);
  EXPECT_EQ(lowered, 2);
  EXPECT_FALSE(idf::CrystalStaysOn());
  EXPECT_FALSE(idf::LowPowerPinsStayOn());
  idf::Hw() = {};
  idf::InMetalio4Plus() = false;
}

}  // namespace

// The rest of the board, as far as the power port uses it.

ParkedBoard ParkMetalio4PlusForSleep() noexcept { std::_Exit(idf::Power().lightSleep ? EXIT_FAILURE : EXIT_SUCCESS); }
bool UnparkMetalio4PlusAfterSleep() noexcept { return true; }
LightSleepTry LightSleepUntilExpanderChanges() noexcept { return {}; }
void PulseMetalio4PlusOff() noexcept {}
void ConnectMetalio4PlusUsb(bool /*connect*/) noexcept {}
void StopMetalio4PlusInput() noexcept {}

}  // namespace bn::hw
