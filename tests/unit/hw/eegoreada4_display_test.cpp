#include <driver/gpio.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <span>
#include <vector>

#include "core/display.h"
#include "core/start.h"
#include "eegoreada4/board.h"
#include "eegoreada4/display.h"
#include "hw/plane_controller.h"
#include "hw/platform.h"
#include "idf_model.h"

// The Eegoread A4's panel driver, compiled as the firmware compiles it
// (idf_model.h), over a model of the panel's controller. The tests follow the
// controller's drive voltages: the driver may reset it only once they are
// off, unless it never finishes what it is doing.

namespace bn::hw {
namespace {

namespace idf = test::idf;

constexpr int kReset = GPIO_NUM_13;
constexpr int kDataNotCommand = GPIO_NUM_14;
constexpr int kBusy = GPIO_NUM_41;

constexpr std::uint8_t kPowerOff = 0x02;
constexpr std::uint8_t kPowerOn = 0x04;
constexpr std::uint8_t kDeepSleep = 0x07;
constexpr std::uint8_t kRefresh = 0x12;

core::StartCause startCause = core::StartCause::kPowerOn;
// Whether a test of this run has already started the driver, which asks why
// the device started only once.
bool startedBefore = false;

// The controller: BUSY low while it switches its voltages on or off or
// refreshes the panel. It ignores every command meanwhile.
class Controller {
 public:
  Controller() {
    idf::Hw() = {};
    idf::Hw().pinLevel = [this](int pin) { return pin != kBusy || !busy; };
    idf::Hw().pinChanged = [this](int pin, bool high) {
      if (pin == kReset && !high) {
        Reset();
      }
    };
    idf::Hw().spiSent = [this](std::span<const std::uint8_t> bytes) {
      if (!idf::Driven(kDataNotCommand) && !bytes.empty()) {
        Command(bytes.front());
      }
    };
  }
  ~Controller() { idf::Hw() = {}; }
  Controller(const Controller&) = delete;
  Controller& operator=(const Controller&) = delete;

  bool busy = false;
  bool voltages = false;
  bool asleep = false;
  std::vector<std::uint8_t> commands;  // Of the three above, and deep sleep.
  unsigned resets = 0;
  unsigned resetsWithVoltages = 0;

  // What goes wrong. BUSY falls this long after a power-on command, whose
  // voltages come up all the same.
  std::uint32_t powerOnBeginsUs = 20;
  std::uint32_t refreshUs = 400'000;
  bool refreshNeverEnds = false;
  unsigned powerOffsIgnored = 0;

 private:
  void Command(std::uint8_t command) {
    if (busy || asleep) {
      return;
    }
    switch (command) {
      case kPowerOn:
        commands.push_back(command);
        voltages = true;
        Work(powerOnBeginsUs, 45'000);
        break;
      case kPowerOff:
        commands.push_back(command);
        if (powerOffsIgnored > 0) {
          --powerOffsIgnored;
          break;
        }
        Work(20, 40'000, true);
        break;
      case kRefresh:
        commands.push_back(command);
        Work(20, refreshNeverEnds ? 1'000'000'000 : refreshUs);
        break;
      case kDeepSleep:
        commands.push_back(command);
        asleep = true;
        break;
      default:
        break;
    }
  }

  void Work(std::uint32_t beginsUs, std::uint32_t takesUs, bool switchesOff = false) {
    const unsigned run = resets;
    idf::After(beginsUs, [this, run] { busy = busy || run == resets; });
    idf::After(beginsUs + takesUs, [this, run, switchesOff] {
      if (run != resets) {
        return;
      }
      busy = false;
      voltages = voltages && !switchesOff;
      idf::Interrupt(kBusy);
    });
  }

  void Reset() {
    ++resets;
    resetsWithVoltages += voltages ? 1U : 0U;
    voltages = false;
    busy = false;
    asleep = false;
  }
};

class EegoreadA4Display : public ::testing::Test {
 protected:
  // Leaves the driver stopped for the next test in the same run.
  void TearDown() override {
    controller.refreshNeverEnds = false;
    panel.Stop();
    startedBefore = true;
  }

 public:
  void Start() {
    ASSERT_TRUE(panel.Start());
    controller.commands.clear();
    controller.resets = 0;
  }

  // Runs until the driver has nothing under way, or for `mostUs`.
  void Settle(std::uint64_t mostUs = 5'000'000) {
    const std::uint64_t from = idf::NowUs();
    while (panel.Busy() && idf::NowUs() - from < mostUs) {
      idf::WaitUs(10'000);
    }
  }

  // The model outlives the controller's last events.
  Controller& controller = *new Controller;
  PlaneController& panel = EegoreadA4Panel();
};

// These come first: only the first start of the run asks why the device
// started, so a run of the whole program skips the second. CTest runs each
// test in a run of its own.
class EegoreadA4AfterCrash : public EegoreadA4Display {
 public:
  void StartAfter(core::StartCause cause) {
    startCause = cause;
    // The run before ended in the middle of a refresh.
    controller.voltages = true;
    controller.busy = true;
    // The model outlives the test; the test itself may end before this.
    idf::After(600'000, [&model = controller] { model.busy = false; });
    ASSERT_TRUE(panel.Start());
    startCause = core::StartCause::kPowerOn;
    EXPECT_EQ(controller.resets, 1U);
    EXPECT_EQ(controller.resetsWithVoltages, 0U);
    EXPECT_EQ(controller.commands, (std::vector<std::uint8_t>{kPowerOff}));
  }
};

TEST_F(EegoreadA4AfterCrash, SwitchesOffTheVoltagesThatACrashLeftOnBeforeItsFirstReset) {
  if (startedBefore) {
    GTEST_SKIP() << "the driver has already started in this run";
  }
  StartAfter(core::StartCause::kCrash);
}

TEST_F(EegoreadA4AfterCrash, SwitchesOffTheVoltagesThatAWatchdogLeftOnBeforeItsFirstReset) {
  if (startedBefore) {
    GTEST_SKIP() << "the driver has already started in this run";
  }
  StartAfter(core::StartCause::kWatchdog);
}

TEST_F(EegoreadA4Display, SendsNoPowerOffAtAnOrdinaryStart) {
  ASSERT_TRUE(panel.Start());
  EXPECT_EQ(controller.resets, 1U);
  EXPECT_TRUE(controller.commands.empty());
}

TEST_F(EegoreadA4Display, SwitchesTheVoltagesOffBeforeItStopsAControllerAtRest) {
  Start();
  ASSERT_TRUE(panel.StartRefresh(core::RefreshMode::kFast, AfterRefresh::kStayPowered));
  Settle();
  ASSERT_TRUE(controller.voltages);
  panel.Stop();
  EXPECT_EQ(controller.commands, (std::vector<std::uint8_t>{kPowerOn, kRefresh, kPowerOff}));
  EXPECT_EQ(controller.resets, 1U);
  EXPECT_EQ(controller.resetsWithVoltages, 0U);
}

TEST_F(EegoreadA4Display, WaitsForARefreshToEndBeforeItStopsTheController) {
  Start();
  controller.refreshUs = 1'478'000;  // The longest: a full refresh.
  ASSERT_TRUE(panel.StartRefresh(core::RefreshMode::kFull, AfterRefresh::kPowerOff));
  Settle(100'000);
  ASSERT_EQ(controller.commands.back(), kRefresh);
  ASSERT_TRUE(controller.busy);
  panel.Stop();
  EXPECT_EQ(controller.commands, (std::vector<std::uint8_t>{kPowerOn, kRefresh, kPowerOff}));
  EXPECT_EQ(controller.resets, 1U);
  EXPECT_EQ(controller.resetsWithVoltages, 0U);
}

TEST_F(EegoreadA4Display, CountsTheVoltagesAsOnWhenItNeverSawTheControllerSwitchThemOn) {
  Start();
  controller.powerOnBeginsUs = 5'000;
  EXPECT_FALSE(panel.StartRefresh(core::RefreshMode::kFast, AfterRefresh::kStayPowered));
  ASSERT_TRUE(controller.voltages);
  panel.Stop();
  EXPECT_EQ(controller.resets, 1U);
  EXPECT_EQ(controller.resetsWithVoltages, 0U);
}

TEST_F(EegoreadA4Display, CountsTheVoltagesAsOnUntilTheControllerHasSwitchedThemOff) {
  Start();
  ASSERT_TRUE(panel.StartRefresh(core::RefreshMode::kFast, AfterRefresh::kStayPowered));
  Settle();
  ASSERT_TRUE(panel.PowerOff());
  ASSERT_TRUE(controller.voltages) << "the command was only sent";
  panel.Stop();
  EXPECT_EQ(controller.resets, 1U);
  EXPECT_EQ(controller.resetsWithVoltages, 0U);
  EXPECT_EQ(std::ranges::count(controller.commands, kPowerOff), 1);
}

TEST_F(EegoreadA4Display, AsksAgainWhenTheControllerIgnoresAPowerOff) {
  Start();
  ASSERT_TRUE(panel.StartRefresh(core::RefreshMode::kFast, AfterRefresh::kStayPowered));
  Settle();
  controller.powerOffsIgnored = 1;
  EXPECT_FALSE(panel.PowerOff());
  ASSERT_TRUE(controller.voltages);
  controller.powerOffsIgnored = 2;
  panel.Stop();
  EXPECT_EQ(controller.resets, 1U);
  EXPECT_EQ(controller.resetsWithVoltages, 0U);
}

TEST_F(EegoreadA4Display, StillStopsAControllerThatNeverFinishesWithinTheWatchdogsTime) {
  Start();
  controller.refreshNeverEnds = true;
  ASSERT_TRUE(panel.StartRefresh(core::RefreshMode::kFast, AfterRefresh::kStayPowered));
  Settle(100'000);
  const std::uint64_t asked = idf::NowUs();
  panel.Stop();
  EXPECT_LT(idf::NowUs() - asked, 3'000'000U);
  EXPECT_EQ(controller.resets, 1U);
  // Nothing but the reset could stop it.
  EXPECT_EQ(controller.resetsWithVoltages, 1U);
}

}  // namespace

bool IsEegoreadA4() noexcept { return true; }
core::StartCause WhyStarted() noexcept { return startCause; }

}  // namespace bn::hw
