#include <driver/gpio.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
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

constexpr int kClock = GPIO_NUM_42;
constexpr int kDataOut = GPIO_NUM_45;
constexpr int kSelect = GPIO_NUM_21;
constexpr int kReset = GPIO_NUM_13;
constexpr int kDataNotCommand = GPIO_NUM_14;
constexpr int kBusy = GPIO_NUM_41;

constexpr std::uint8_t kPowerOff = 0x02;
constexpr std::uint8_t kPowerOn = 0x04;
constexpr std::uint8_t kDeepSleep = 0x07;
constexpr std::uint8_t kRefresh = 0x12;
constexpr std::uint8_t kFirstTable = 0x20;
constexpr std::uint8_t kFrameRate = 0x30;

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
    idf::InEegoreadA4() = true;
    idf::Hw().pinLevel = [this](int pin) { return pin != kBusy || !busy; };
    idf::Hw().pinChanged = [this](int pin, bool high) {
      if (pin == kReset && !high) {
        Reset();
      }
    };
    idf::Hw().spiSent = [this](std::span<const std::uint8_t> bytes) {
      if (idf::Driven(kDataNotCommand)) {
        Data(bytes);
      } else if (!bytes.empty()) {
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
  std::uint8_t frameRate = 0;
  // The tables as last sent: the common electrode's, then those for a pixel that
  // both planes mark, the new alone, the old alone, and neither.
  std::array<std::vector<std::uint8_t>, 5> tables;
  unsigned resets = 0;
  unsigned resetsWithVoltages = 0;

  // What goes wrong. BUSY falls this long after a power-on command, whose
  // voltages come up all the same.
  std::uint32_t powerOnBeginsUs = 20;
  std::uint32_t refreshUs = 400'000;
  bool refreshNeverEnds = false;
  unsigned powerOffsIgnored = 0;

 private:
  void Data(std::span<const std::uint8_t> bytes) {
    if (busy || asleep || bytes.empty()) {
      return;
    }
    if (last_ == kFrameRate) {
      frameRate = bytes.front();
    } else if (last_ >= kFirstTable && last_ - kFirstTable < static_cast<int>(tables.size())) {
      // The driver sends a table in more than one piece.
      std::vector<std::uint8_t>& table = tables.at(last_ - kFirstTable);
      table.insert(table.end(), bytes.begin(), bytes.end());
    }
  }

  void Command(std::uint8_t command) {
    if (busy || asleep) {
      return;
    }
    last_ = command;
    if (command >= kFirstTable && command - kFirstTable < static_cast<int>(tables.size())) {
      tables.at(command - kFirstTable).clear();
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

  std::uint8_t last_ = 0;  // The command whose bytes come next.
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

TEST_F(EegoreadA4Display, HoldsTheControllersLinesThroughLightSleep) {
  Start();
  for (const int pin : {kClock, kDataOut, kSelect, kDataNotCommand, kReset}) {
    EXPECT_TRUE(idf::KeptThroughSleep(pin)) << "GPIO" << pin;
  }
}

// How many frames a table lasts, and how many of them drive toward white.
struct Frames {
  unsigned all = 0;
  unsigned toWhite = 0;
  bool operator==(const Frames&) const = default;
};
Frames FramesOf(std::span<const std::uint8_t> table) {
  Frames frames;
  for (std::size_t group = 0; group + 7 <= table.size(); group += 7) {
    for (const std::uint8_t phase : table.subspan(group + 1, 4)) {
      frames.all += phase & 0x3FU;
      frames.toWhite += (phase >> 6U) == 2 ? phase & 0x3FU : 0U;
    }
  }
  return frames;
}

TEST_F(EegoreadA4Display, DrivesLightGrayLongerThanDarkAndLeavesBlackAndWhiteAlone) {
  Start();
  // The maker's frame rate. A faster one draws lines along the panel's rows.
  EXPECT_EQ(controller.frameRate, 0x0F);
  ASSERT_TRUE(panel.StartRefresh(core::RefreshMode::kFast, AfterRefresh::kStayPowered));
  Settle();
  EXPECT_EQ(FramesOf(controller.tables[0]), (Frames{.all = 18}));
  ASSERT_TRUE(panel.StartGrayRefresh(AfterRefresh::kPowerOff));
  Settle();
  EXPECT_EQ(controller.frameRate, 0x0F);
  // Every table lasts as long as the pass. A pixel that both planes mark is dark
  // gray, and one that the old plane marks alone is light gray.
  EXPECT_EQ(FramesOf(controller.tables[0]), (Frames{.all = 6}));
  EXPECT_EQ(FramesOf(controller.tables[1]), (Frames{.all = 6, .toWhite = 3}));
  EXPECT_EQ(FramesOf(controller.tables[2]), (Frames{.all = 6}));
  EXPECT_EQ(FramesOf(controller.tables[3]), (Frames{.all = 6, .toWhite = 6}));
  EXPECT_EQ(FramesOf(controller.tables[4]), (Frames{.all = 6}));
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

const I2cBoard kEegoreadA4Board{[]() noexcept {
  static std::byte bus{};
  return idf::InEegoreadA4() ? reinterpret_cast<i2c_master_bus_handle_t>(&bus) : nullptr;
}};
core::StartCause WhyStarted() noexcept { return startCause; }

}  // namespace bn::hw
