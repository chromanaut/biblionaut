#include <driver/gpio.h>
#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <optional>
#include <span>

#include "core/display.h"
#include "core/input.h"
#include "core/power.h"
#include "eegoreada4/board.h"
#include "eegoreada4/display.h"
#include "eegoreada4/gslx680.h"
#include "eegoreada4/light.h"
#include "eegoreada4/power.h"
#include "esp32/start_press.h"
#include "hw/plane_controller.h"
#include "hw/platform.h"
#include "idf_model.h"

// Tests the Eegoread A4's power port and its input, with power management, over
// a model of the gauge, the keys, and the touch controller. idf_model.h
// replaces ESP-IDF. The tests follow a touch or a key from a light sleep to the
// application.

namespace bn::hw {

// Replaces the touch controller's program, which the firmware's build embeds.
// The driver checks only the page number at the start of each page.
extern "C" {
std::uint8_t kGslx680Program[Gslx680::kProgramBytes];  // NOLINT(readability-identifier-naming)
}

namespace {

namespace idf = test::idf;

constexpr int kTouchReset = GPIO_NUM_3;
constexpr int kTouchInterrupt = GPIO_NUM_9;
constexpr int kLightEnable = GPIO_NUM_12;
constexpr int kPanelBusy = GPIO_NUM_41;
constexpr std::uint8_t kGauge = 0x62;

// A model of the touch controller with its program running. It scans the glass
// continuously, and each scan replaces the previous report.
class TouchController {
 public:
  static constexpr std::uint64_t kScanUs = 18'500;
  static constexpr std::uint32_t kCenter = 0x11C00140;

  bool Read(std::uint8_t reg, std::uint8_t& value) {
    if (reg == 0xF0) {
      value = 0x12;
      return true;
    }
    if (reg == 0xB0 || reg == 0x80) {
      // Each burst of reads begins at one of two registers.
      const auto scan = static_cast<std::uint32_t>(idf::NowUs() / kScanUs);
      const std::uint32_t header = (scan << 16U) | 0x8000U | (onGlass == 0 ? 0U : 1U);
      const bool report = reg == 0x80;
      reports += report ? 1U : 0U;
      if (report) {
        words_ = {header, onGlass, 0, 0, scan, header};
      } else {
        words_ = {kSignature, scan};
      }
      first_ = reg;
    }
    const unsigned at = reg - unsigned{first_};
    value = static_cast<std::uint8_t>(words_.at(at / 4) >> (8U * (at % 4)));
    return true;
  }

  std::uint32_t onGlass = 0;
  unsigned reports = 0;  // How many reports the driver has read.

 private:
  static constexpr std::uint32_t kSignature = 0x47534C47;
  std::array<std::uint32_t, 6> words_{};
  std::uint8_t first_ = 0;
};

// The parts of an A4 Lite, which has no light. The object is never freed,
// because the touch task continues after each test.
struct Unit {
  TouchController touch;
  bool upKeyDown = false;
  bool powerKeyDown = false;
  bool touchPulse = false;
};
Unit& TheUnit() {
  static Unit unit;
  return unit;
}

void SetUpUnit() {
  idf::InEegoreadA4() = true;
  TheUnit().upKeyDown = false;
  TheUnit().powerKeyDown = false;
  TheUnit().touchPulse = false;
  idf::Hw().pinLevel = [](int pin) {
    switch (pin) {
      case kEegoreadA4Up:
        return !TheUnit().upKeyDown;
      case kEegoreadA4Down:
        return true;
      case kEegoreadA4Power:
        return TheUnit().powerKeyDown;
      case kTouchInterrupt:
        return TheUnit().touchPulse;
      case kPanelBusy:
        return true;  // The panel's controller is idle.
      default:
        return false;  // The battery does not charge.
    }
  };
  idf::Hw().i2cWrite = [](std::uint8_t /*reg*/, std::uint8_t /*value*/) {
    return idf::I2cAddress() == kEegoreadTouchAddress;
  };
  idf::Hw().i2cRead = [](std::uint8_t reg, std::uint8_t& value) {
    value = 0;  // The gauge is awake.
    return idf::I2cAddress() == kGauge ||
           (idf::I2cAddress() == kEegoreadTouchAddress && TheUnit().touch.Read(reg, value));
  };
}

void LeaveUnit() {
  idf::Hw() = {};
  idf::InEegoreadA4() = false;
  idf::ComputerConnected() = false;
}

class EegoreadA4PowerTest : public ::testing::Test {
 protected:
  void SetUp() override {
    SetUpUnit();
    ASSERT_TRUE(power.Start());
  }
  void TearDown() override {
    EXPECT_TRUE(power.SetMode(core::PowerMode::kAwake));
    LeaveUnit();
  }

 public:
  core::Power& power = EegoreadA4PowerPort();
};

TEST_F(EegoreadA4PowerTest, SleepsLightlyAtFullSpeed) {
  ASSERT_TRUE(power.SetMode(core::PowerMode::kLightSleep));
  EXPECT_TRUE(idf::Power().lightSleep);
  EXPECT_EQ(idf::Power().slowestMhz, 240);
  EXPECT_EQ(idf::Power().fastestMhz, 240);
  ASSERT_TRUE(power.SetMode(core::PowerMode::kAwake));
  EXPECT_FALSE(idf::Power().lightSleep);
}

TEST_F(EegoreadA4PowerTest, KeepsTheBoardsPowerOnThroughLightSleep) {
  ASSERT_TRUE(power.SetMode(core::PowerMode::kLightSleep));
  EXPECT_TRUE(idf::KeptThroughSleep(kEegoreadA4PowerHold));
}

TEST_F(EegoreadA4PowerTest, RefusesALoweredClockAndChangesNothing) {
  ASSERT_TRUE(power.SetMode(core::PowerMode::kLightSleep));
  EXPECT_FALSE(power.SetMode(core::PowerMode::kLowClock));
  EXPECT_TRUE(idf::Power().lightSleep);
  EXPECT_EQ(idf::Power().slowestMhz, 240);
}

TEST_F(EegoreadA4PowerTest, RefusesToSleepOnAnotherBoard) {
  idf::InEegoreadA4() = false;
  EXPECT_FALSE(power.SetMode(core::PowerMode::kLightSleep));
  EXPECT_FALSE(idf::Power().lightSleep);
  EXPECT_TRUE(power.SetMode(core::PowerMode::kAwake));
}

TEST_F(EegoreadA4PowerTest, CountsEachLightSleep) {
  ASSERT_TRUE(power.SetMode(core::PowerMode::kLightSleep));
  const core::SleepStats before = power.Sleeping();
  (void)idf::SleepLightly(28'000);
  const core::SleepStats after = power.Sleeping();
  EXPECT_EQ(after.sleeps - before.sleeps, 1U);
  EXPECT_EQ(after.asleepUs - before.asleepUs, 28'000U);
}

// Sleep() does not return. If the board does not switch the chip off, the chip
// enters deep sleep.
TEST_F(EegoreadA4PowerTest, StaysAwakeOnAComputerBeforeItSwitchesTheBoardOff) {
  // Runs the test again in a separate process, without the tasks of other
  // tests.
  GTEST_FLAG_SET(death_test_style, "threadsafe");
  ASSERT_TRUE(power.SetMode(core::PowerMode::kLightSleep));
  gpio_set_level(kEegoreadA4PowerHold, 1);
  idf::ComputerConnected() = true;
  idf::After(500'000, [] {
    if (idf::Power().lightSleep || !idf::Driven(kEegoreadA4PowerHold)) {
      std::_Exit(EXIT_FAILURE);
    }
    idf::ComputerConnected() = false;
  });
  idf::Hw().deepSleep = [] {
    std::_Exit(idf::ComputerConnected() || idf::Driven(kEegoreadA4PowerHold) ? EXIT_FAILURE : EXIT_SUCCESS);
  };
  EXPECT_EXIT(power.Sleep(), ::testing::ExitedWithCode(EXIT_SUCCESS), "");
}

// The power check switches the device off while light sleep is enabled.
TEST_F(EegoreadA4PowerTest, LeavesLightSleepBeforeItSwitchesTheBoardOff) {
  GTEST_FLAG_SET(death_test_style, "threadsafe");
  ASSERT_TRUE(power.SetMode(core::PowerMode::kLightSleep));
  gpio_set_level(kEegoreadA4PowerHold, 1);
  idf::After(50'000, [] {
    if (idf::Power().lightSleep || !idf::Driven(kEegoreadA4PowerHold)) {
      std::_Exit(EXIT_FAILURE);
    }
  });
  idf::Hw().deepSleep = [] { std::_Exit(idf::Driven(kEegoreadA4PowerHold) ? EXIT_FAILURE : EXIT_SUCCESS); };
  EXPECT_EXIT(power.SwitchOff(), ::testing::ExitedWithCode(EXIT_SUCCESS), "");
}

class EegoreadA4InputTest : public ::testing::Test {
 protected:
  void SetUp() override {
    SetUpUnit();
    for (std::size_t page = 0; page * Gslx680::kPageBytes < Gslx680::kProgramBytes; ++page) {
      kGslx680Program[page * Gslx680::kPageBytes] = static_cast<std::uint8_t>(page);
    }
    ASSERT_TRUE(input.Start());
    input.TakeTouches();
    // The touch task loads the controller's program in the first test of a run.
    idf::WaitUs(5'000'000);
    ReadKeys();
    ReadKeys();
  }
  void TearDown() override {
    TheUnit().touch.onGlass = 0;
    TheUnit().upKeyDown = false;
    idf::WaitUs(200'000);
    ReadKeys();
    ReadKeys();
    while (Event()) {
    }
    EXPECT_EQ(idf::AwakeHolds(), 0);
    LeaveUnit();
  }

  std::optional<core::InputEvent> Event() {
    core::InputEvent event{};
    return input.Next(event) ? std::optional(event) : std::nullopt;
  }

  static core::InputEventKind KindOf(const std::optional<core::InputEvent>& event) {
    return event.value_or(core::InputEvent{}).kind;
  }

 public:
  // Runs the keys' timer, as ESP-IDF does after the chip wakes, and the tasks
  // that the timer wakes.
  static void ReadKeys() {
    idf::RunTimer("keys");
    idf::WaitUs(100);
  }

  core::Input& input = SystemInput();
  TouchController& touch = TheUnit().touch;
};

TEST_F(EegoreadA4InputTest, LetsTheChipSleepWhileNothingIsTouched) { EXPECT_EQ(idf::AwakeHolds(), 0); }

TEST_F(EegoreadA4InputTest, FindsTheFingerThatWokeTheChip) {
  touch.onGlass = TouchController::kCenter;
  // The pulse ends before the chip has woken.
  ASSERT_TRUE(idf::SleepLightly(10'000, kTouchInterrupt));
  EXPECT_FALSE(input.Pending());
  ReadKeys();
  EXPECT_TRUE(input.Pending());
  const auto event = Event();
  ASSERT_TRUE(event.has_value());
  EXPECT_EQ(KindOf(event), core::InputEventKind::kTouch);
}

TEST_F(EegoreadA4InputTest, FindsAFingerWhosePulseBeganWhileTheChipWoke) {
  touch.onGlass = TouchController::kCenter;
  TheUnit().touchPulse = true;
  ASSERT_FALSE(idf::SleepLightly(28'000));
  ReadKeys();
  EXPECT_EQ(KindOf(Event()), core::InputEventKind::kTouch);
}

TEST_F(EegoreadA4InputTest, StaysAwakeUntilTheFingerLiftsAndThenSleepsAgain) {
  touch.onGlass = TouchController::kCenter;
  ASSERT_TRUE(idf::SleepLightly(10'000, kTouchInterrupt));
  ReadKeys();
  EXPECT_EQ(idf::AwakeHolds(), 1);
  ASSERT_TRUE(Event().has_value());

  // While the chip is awake, the pin's interrupt is for its edge again, so the
  // task sees the lift before the 30 ms after which it checks by itself.
  touch.onGlass = 0;
  idf::WaitUs(TouchController::kScanUs);
  EXPECT_EQ(idf::AwakeHolds(), 1);
  EXPECT_FALSE(Event().has_value());
  idf::Interrupt(kTouchInterrupt);
  idf::WaitUs(100);
  EXPECT_EQ(KindOf(Event()), core::InputEventKind::kTouchLift);
  EXPECT_EQ(idf::AwakeHolds(), 0);
}

TEST_F(EegoreadA4InputTest, LeavesTheControllerAloneAfterASleepThatNothingEnded) {
  const unsigned before = touch.reports;
  for (int sleep = 0; sleep < 10; ++sleep) {
    ASSERT_FALSE(idf::SleepLightly(28'000));
    ReadKeys();
  }
  EXPECT_EQ(touch.reports, before);
}

TEST_F(EegoreadA4InputTest, StaysAwakeWhileAKeyIsDownOrChanging) {
  TheUnit().upKeyDown = true;
  (void)idf::SleepLightly(28'000);
  ReadKeys();
  EXPECT_EQ(idf::AwakeHolds(), 1) << "one reading alone settles nothing";
  ReadKeys();
  EXPECT_EQ(KindOf(Event()), core::InputEventKind::kPress);
  ReadKeys();
  EXPECT_EQ(idf::AwakeHolds(), 1);
  TheUnit().upKeyDown = false;
  ReadKeys();
  EXPECT_EQ(idf::AwakeHolds(), 1);
  ReadKeys();
  EXPECT_EQ(KindOf(Event()), core::InputEventKind::kRelease);
  EXPECT_EQ(idf::AwakeHolds(), 0);
}

// The exit codes of RefreshAfterAPressOfPower().
constexpr int kRefreshed = 3;
constexpr int kSwitchedOff = 4;

// The Power key starts the device. If `bumped`, the key is released for a
// moment while the application prepares its first page. The application then
// starts a refresh.
void RefreshAfterAPressOfPower(bool bumped) {
  PlaneController& panel = EegoreadA4Panel();
  if (!panel.Start()) {
    std::_Exit(EXIT_FAILURE);
  }
  const std::uint64_t startedUs = idf::NowUs();
  idf::StartFromPowerOff(0);
  EegoreadA4StartPress().Watch();
  for (const bool down : {true, !bumped, true}) {
    TheUnit().powerKeyDown = down;
    EegoreadA4InputTest::ReadKeys();
    EegoreadA4InputTest::ReadKeys();
  }
  gpio_set_level(kEegoreadA4PowerHold, 1);
  idf::Hw().spiSent = [startedUs](std::span<const std::uint8_t> /*bytes*/) {
    std::_Exit(idf::NowUs() - startedUs < core::kHoldUs ? EXIT_FAILURE : kRefreshed);
  };
  idf::Hw().deepSleep = [] { std::_Exit(idf::Driven(kEegoreadA4PowerHold) ? EXIT_FAILURE : kSwitchedOff); };
  (void)panel.StartRefresh(core::RefreshMode::kFull, AfterRefresh::kPowerOff);
}

TEST_F(EegoreadA4InputTest, RefreshesThePanelOnlyOncePowerHasBeenHeld) {
  // The program has only one object for the press, so each case runs in a
  // separate process.
  GTEST_FLAG_SET(death_test_style, "threadsafe");
  EXPECT_EXIT(RefreshAfterAPressOfPower(false), ::testing::ExitedWithCode(kRefreshed), "");
}

TEST_F(EegoreadA4InputTest, SwitchesOffInsteadOfRefreshingThePanelAfterABumpOfPower) {
  GTEST_FLAG_SET(death_test_style, "threadsafe");
  EXPECT_EXIT(RefreshAfterAPressOfPower(true), ::testing::ExitedWithCode(kSwitchedOff), "");
}

TEST_F(EegoreadA4InputTest, HoldsTheLinesOfTheTouchControllerAndTheLightThroughSleep) {
  StartEegoreadLight();
  EXPECT_TRUE(idf::KeptThroughSleep(kTouchReset));
  EXPECT_TRUE(idf::KeptThroughSleep(kLightEnable));
}

}  // namespace

// The rest of the board's code that the power port and the input use.

bool EegoreadA4MayHaveGauge() noexcept { return true; }
void ReadyEegoreadA4Keys() noexcept {}

}  // namespace bn::hw
