#include <driver/gpio.h>
#include <gtest/gtest.h>

#include <cstdint>
#include <vector>

#include "core/power.h"
#include "idf_model.h"
#include "papers3/power.h"

// Tests the PaperS3's power port, with power management, over a model of its
// pins and its converter. idf_model.h replaces ESP-IDF.

namespace bn::hw {
namespace {

namespace idf = test::idf;

constexpr int kBatteryChannel = 2;
constexpr int kUsbChannel = 4;
constexpr int kPowerOff = GPIO_NUM_44;
constexpr int kChargeStatus = GPIO_NUM_4;

class PaperS3PowerTest : public ::testing::Test {
 protected:
  void SetUp() override {
    idf::InPaperS3() = true;
    idf::Hw().pinLevel = [this](int pin) { return pin != kChargeStatus || !charging; };
    idf::Hw().converter = [this](int channel) {
      usbReadings += channel == kUsbChannel ? 1U : 0U;
      return channel == kBatteryChannel ? batteryMv / 2 : usbMv;
    };
    ASSERT_TRUE(power.Start());
    // All the tests in a run share one port. After this time, it no longer uses
    // the last test's readings.
    idf::WaitUs(10'000'000);
  }
  void TearDown() override {
    idf::Hw() = {};
    idf::InPaperS3() = false;
  }

 public:
  core::Power& power = PaperS3Power();
  int batteryMv = 3800;
  int usbMv = 0;
  bool charging = false;
  unsigned usbReadings = 0;
};

TEST_F(PaperS3PowerTest, ReportsTheWakeGestureOfTheSelectedBoard) {
  EXPECT_EQ(power.Controls().key, core::PowerKey::kWakeOnly);
  EXPECT_EQ(power.Controls().wake, core::WakeGesture::kPress);
}

TEST_F(PaperS3PowerTest, SleepsLightlyAtFullSpeedAndKeepsThePowerOffLineSteady) {
  ASSERT_TRUE(power.SetMode(core::PowerMode::kLightSleep));
  EXPECT_TRUE(idf::Power().lightSleep);
  EXPECT_EQ(idf::Power().slowestMhz, 240);
  EXPECT_EQ(idf::Power().fastestMhz, 240);
  // Pulses on this line switch the board off, and light sleep would otherwise
  // release the line at every turn of the loop.
  EXPECT_TRUE(idf::KeptThroughSleep(kPowerOff));

  ASSERT_TRUE(power.SetMode(core::PowerMode::kAwake));
  EXPECT_FALSE(idf::Power().lightSleep);
}

TEST_F(PaperS3PowerTest, RefusesALoweredClockAndChangesNothing) {
  ASSERT_TRUE(power.SetMode(core::PowerMode::kLightSleep));
  EXPECT_FALSE(power.SetMode(core::PowerMode::kLowClock));
  EXPECT_TRUE(idf::Power().lightSleep);
  EXPECT_EQ(idf::Power().slowestMhz, 240);
  ASSERT_TRUE(power.SetMode(core::PowerMode::kAwake));
}

TEST_F(PaperS3PowerTest, CountsEachLightSleepAndMarksTheChipAsAsleepOnlyDuringIt) {
  ASSERT_TRUE(power.SetMode(core::PowerMode::kLightSleep));
  const core::SleepStats before = power.Sleeping();
  idf::SleepLightly(28'000);
  EXPECT_TRUE(idf::WasMarkedAsleep());
  EXPECT_FALSE(idf::MarkedAsleep());
  // ESP-IDF reports 0 for an attempt in which the chip did not sleep.
  idf::SleepLightly(0);
  EXPECT_FALSE(idf::MarkedAsleep());
  idf::SleepLightly(12'000);

  const core::SleepStats after = power.Sleeping();
  EXPECT_EQ(after.sleeps - before.sleeps, 2U);
  EXPECT_EQ(after.asleepUs - before.asleepUs, 40'000U);
  ASSERT_TRUE(power.SetMode(core::PowerMode::kAwake));
}

TEST_F(PaperS3PowerTest, MeasuresTheBatteryBeforeItsDivider) {
  batteryMv = 4020;
  const core::BatteryReading battery = power.Battery();
  EXPECT_TRUE(battery.ok);
  EXPECT_TRUE(battery.calibrated);
  EXPECT_EQ(battery.millivolts, 4020);
}

TEST_F(PaperS3PowerTest, MeasuresUsbPowerAFewTimesASecondHoweverOftenItIsAsked) {
  EXPECT_FALSE(power.ExternalPower());
  const unsigned once = usbReadings;
  ASSERT_GT(once, 0U);
  usbMv = 290;
  for (int turn = 0; turn < 8; ++turn) {
    EXPECT_FALSE(power.ExternalPower());
    idf::WaitUs(30'000);
  }
  EXPECT_EQ(usbReadings, once);
  idf::WaitUs(30'000);
  EXPECT_TRUE(power.ExternalPower());
  EXPECT_EQ(usbReadings, 2 * once);
}

TEST_F(PaperS3PowerTest, KeepsItsAnswerAboutUsbPowerWhileTheConverterFails) {
  usbMv = 290;
  EXPECT_TRUE(power.ExternalPower());
  usbMv = -1;
  idf::WaitUs(1'000'000);
  EXPECT_TRUE(power.ExternalPower()) << "a failed measurement does not show that USB power is absent";
  usbMv = 0;
  idf::WaitUs(1'000'000);
  EXPECT_FALSE(power.ExternalPower());
  usbMv = -1;
  idf::WaitUs(1'000'000);
  EXPECT_FALSE(power.ExternalPower());
}

TEST_F(PaperS3PowerTest, ConfirmsThatItIsOnItsBatteryFromAFreshMeasurement) {
  EXPECT_FALSE(power.ExternalPower());
  EXPECT_TRUE(power.ConfirmOnBattery());
  usbMv = 290;
  EXPECT_FALSE(power.ExternalPower()) << "the port measured again too soon for this test";
  EXPECT_FALSE(power.ConfirmOnBattery());
  usbMv = 0;
  charging = true;
  EXPECT_FALSE(power.ConfirmOnBattery());
  charging = false;
  usbMv = -1;
  EXPECT_FALSE(power.ConfirmOnBattery()) << "a failed measurement does not show that USB power is absent";
}

TEST_F(PaperS3PowerTest, SwitchesOffWhereItsModelPutsAnEmptyBattery) {
  const core::BatteryModel* model = power.Model();
  ASSERT_NE(model, nullptr);
  EXPECT_EQ(power.SwitchOffUnderMv(), 3400);
  EXPECT_EQ(power.SwitchOffUnderMv(), model->millivoltsAtTenths.front());
}

TEST_F(PaperS3PowerTest, AsksForPowerOffInFivePulsesAndStopsWhenUsbPowerArrives) {
  std::vector<std::uint64_t> fell;
  idf::Hw().pinChanged = [&fell](int pin, bool high) {
    if (pin == kPowerOff && !high) {
      fell.push_back(idf::NowUs());
    }
  };
  power.SwitchOff();
  ASSERT_EQ(fell.size(), 5U);
  EXPECT_NEAR(static_cast<double>(fell[1] - fell[0]), 100'000.0, 1'000.0);
  EXPECT_FALSE(idf::IsOutput(kPowerOff));

  // The model's board stays on, so the test can call SwitchOff() again.
  fell.clear();
  idf::After(350'000, [this] { usbMv = 290; });
  power.SwitchOff();
  EXPECT_EQ(fell.size(), 2U);
  EXPECT_TRUE(idf::Driven(kPowerOff));
  EXPECT_FALSE(idf::IsOutput(kPowerOff));
}

}  // namespace
}  // namespace bn::hw
