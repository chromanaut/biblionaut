#include <driver/i2c_master.h>
#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <cstdlib>

#include "core/power.h"
#include "esp32/i2c_board.h"
#include "idf_model.h"
#include "metalio4/board.h"
#include "metalio4/power.h"

// Tests the Metalio E-Ink 4's power port, with power management, over a model
// of the gauge. idf_model.h replaces ESP-IDF.

namespace bn::hw {
namespace {

namespace idf = test::idf;

constexpr std::uint8_t kGauge = 0x55;
constexpr std::uint8_t kCurrentLow = 0x0C;
constexpr std::uint8_t kCurrentHigh = 0x0D;

class Metalio4PowerAtStart : public ::testing::Test {
 protected:
  void SetUp() override {
    idf::InMetalio4() = true;
    idf::Hw().i2cRead = [this](std::uint8_t reg, std::uint8_t& value) {
      if (idf::I2cAddress() != kGauge || !gaugeAnswers) {
        return false;
      }
      if (reg == kCurrentLow || reg == kCurrentHigh) {
        ++currentReadings;
        value = reg == kCurrentLow ? milliamps : 0;
        return true;
      }
      // Every other value of the gauge reads as 3,800 mV.
      value = reg % 2 == 0 ? 0xD8 : 0x0E;
      return true;
    };
  }
  void TearDown() override {
    EXPECT_TRUE(power.SetMode(core::PowerMode::kAwake));
    idf::Hw() = {};
    idf::InMetalio4() = false;
    idf::ComputerConnected() = false;
  }

 public:
  core::Power& power = Metalio4PowerPort();
  bool gaugeAnswers = true;
  std::uint8_t milliamps = 0;
  unsigned currentReadings = 0;
};

class Metalio4PowerTest : public Metalio4PowerAtStart {
 protected:
  void SetUp() override {
    Metalio4PowerAtStart::SetUp();
    ASSERT_TRUE(power.Start());
    // All the tests in a run share one port. After this time, it reads the
    // gauge again.
    idf::WaitUs(10'000'000);
  }
};

// This test must be the first, because the port remembers that a gauge has
// answered.
TEST_F(Metalio4PowerAtStart, ConfirmsTheBatteryOnceAGaugeThatWasSilentAnswers) {
  gaugeAnswers = false;
  ASSERT_FALSE(power.Start());
  EXPECT_FALSE(power.ConfirmOnBattery());

  gaugeAnswers = true;
  EXPECT_TRUE(power.ConfirmOnBattery());
}

TEST_F(Metalio4PowerTest, ReportsWhatTheGaugeMeasures) {
  EXPECT_EQ(power.Battery().millivolts, 3800);
  EXPECT_EQ(power.Current().remainingMah, 3800);
}

TEST_F(Metalio4PowerTest, SleepsLightlyAtFullSpeed) {
  ASSERT_TRUE(power.SetMode(core::PowerMode::kLightSleep));
  EXPECT_TRUE(idf::Power().lightSleep);
  EXPECT_EQ(idf::Power().slowestMhz, 240);
  EXPECT_EQ(idf::Power().fastestMhz, 240);
  ASSERT_TRUE(power.SetMode(core::PowerMode::kAwake));
  EXPECT_FALSE(idf::Power().lightSleep);
}

TEST_F(Metalio4PowerTest, RefusesALoweredClockAndChangesNothing) {
  ASSERT_TRUE(power.SetMode(core::PowerMode::kLightSleep));
  EXPECT_FALSE(power.SetMode(core::PowerMode::kLowClock));
  EXPECT_TRUE(idf::Power().lightSleep);
  EXPECT_EQ(idf::Power().slowestMhz, 240);
}

TEST_F(Metalio4PowerTest, RefusesToSleepOnAnotherBoard) {
  idf::InMetalio4() = false;
  EXPECT_FALSE(power.SetMode(core::PowerMode::kLightSleep));
  EXPECT_FALSE(idf::Power().lightSleep);
  EXPECT_TRUE(power.SetMode(core::PowerMode::kAwake));
}

TEST_F(Metalio4PowerTest, CountsEachLightSleep) {
  ASSERT_TRUE(power.SetMode(core::PowerMode::kLightSleep));
  const core::SleepStats before = power.Sleeping();
  (void)idf::SleepLightly(28'000);
  const core::SleepStats after = power.Sleeping();
  EXPECT_EQ(after.sleeps - before.sleeps, 1U);
  EXPECT_EQ(after.asleepUs - before.asleepUs, 28'000U);
}

// The application calls ExternalPower() at every turn of its loop, even when
// the chip sleeps between turns.
TEST_F(Metalio4PowerTest, NoticesAChargerWithinAQuarterOfASecondHoweverOftenItIsAsked) {
  EXPECT_FALSE(power.ExternalPower());
  const unsigned once = currentReadings;
  milliamps = 100;
  for (int turn = 0; turn < 8; ++turn) {
    EXPECT_FALSE(power.ExternalPower());
    idf::WaitUs(30'000);
  }
  EXPECT_EQ(currentReadings, once);
  idf::WaitUs(30'000);
  EXPECT_TRUE(power.ExternalPower());
}

TEST_F(Metalio4PowerTest, ConfirmsTheBatteryOnlyByAnAnswerFromTheGauge) {
  EXPECT_FALSE(power.ExternalPower());
  EXPECT_TRUE(power.ConfirmOnBattery());

  gaugeAnswers = false;
  EXPECT_FALSE(power.ConfirmOnBattery());
  idf::WaitUs(1'000'000);
  EXPECT_FALSE(power.ConfirmOnBattery());

  gaugeAnswers = true;
  EXPECT_TRUE(power.ConfirmOnBattery());
}

TEST_F(Metalio4PowerTest, AsksTheGaugeAgainBeforeItConfirmsTheBattery) {
  EXPECT_FALSE(power.ExternalPower());
  // Somebody connects a charger just after the loop has called ExternalPower().
  milliamps = 100;
  idf::WaitUs(10'000);
  EXPECT_FALSE(power.ConfirmOnBattery());
}

TEST_F(Metalio4PowerTest, DoesNotConfirmTheBatteryWhileAComputerIsConnected) {
  idf::ComputerConnected() = true;
  EXPECT_FALSE(power.ConfirmOnBattery());
}

// Sleep() does not return. It ends with the pulses that switch the board off,
// and the board below then ends the program.
TEST_F(Metalio4PowerTest, StaysAwakeOnAComputerBeforeItSwitchesTheBoardOff) {
  // Runs the test again in a separate process, without the tasks of other
  // tests.
  GTEST_FLAG_SET(death_test_style, "threadsafe");
  ASSERT_TRUE(power.SetMode(core::PowerMode::kLightSleep));
  idf::ComputerConnected() = true;
  idf::After(500'000, [] {
    if (idf::Power().lightSleep) {
      std::_Exit(EXIT_FAILURE);
    }
    idf::ComputerConnected() = false;
  });
  EXPECT_EXIT(power.Sleep(), ::testing::ExitedWithCode(EXIT_SUCCESS), "");
}

// The power check switches the device off while light sleep is enabled.
TEST_F(Metalio4PowerTest, LeavesLightSleepBeforeItSwitchesTheBoardOff) {
  GTEST_FLAG_SET(death_test_style, "threadsafe");
  ASSERT_TRUE(power.SetMode(core::PowerMode::kLightSleep));
  EXPECT_EXIT(power.SwitchOff(), ::testing::ExitedWithCode(EXIT_SUCCESS), "");
}

}  // namespace

// The rest of the board's code that the power port uses.

const I2cBoard kMetalio4Board{[]() noexcept {
  static std::byte bus{};
  return idf::InMetalio4() ? reinterpret_cast<i2c_master_bus_handle_t>(&bus) : nullptr;
}};
void ReadyMetalio4Keys() noexcept {}
void PulseMetalio4Off() noexcept {
  std::_Exit(idf::ComputerConnected() || idf::Power().lightSleep ? EXIT_FAILURE : EXIT_SUCCESS);
}

}  // namespace bn::hw
