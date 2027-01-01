#include <driver/gpio.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "core/display.h"
#include "hw/plane_controller.h"
#include "idf_model.h"
#include "xteink/board.h"
#include "xteink/panels.h"
#include "xteink/spi_bus.h"

// Tests the X3's panel driver over a model of the panel's controller, which
// records every command with its bytes. idf_model.h replaces ESP-IDF. The tests
// of both boards also cover the driver that the X3 shares with the Eegoread A4
// (hw/parts/uc82xx.h).

namespace bn::hw {
namespace {

namespace idf = test::idf;

constexpr int kSelect = GPIO_NUM_21;
constexpr int kDataNotCommand = GPIO_NUM_4;
constexpr int kReset = GPIO_NUM_5;
constexpr int kBusy = GPIO_NUM_6;

constexpr std::uint8_t kPowerOff = 0x02;
constexpr std::uint8_t kPowerOn = 0x04;
constexpr std::uint8_t kDeepSleep = 0x07;
constexpr std::uint8_t kWriteOldPlane = 0x10;
constexpr std::uint8_t kDataStop = 0x11;
constexpr std::uint8_t kRefresh = 0x12;
constexpr std::uint8_t kWriteNewPlane = 0x13;
constexpr std::uint8_t kVcomDataInterval = 0x50;
constexpr std::uint8_t kPartialWindow = 0x90;
constexpr std::uint8_t kPartialIn = 0x91;
constexpr std::uint8_t kPartialOut = 0x92;

constexpr std::size_t kRowBytes = 99;
constexpr std::size_t kRows = 528;

Board board = Board::kX3;

struct Sent {
  std::uint8_t command = 0;
  std::vector<std::uint8_t> data;
  bool operator==(const Sent&) const = default;
};

// A model of the controller. BUSY is low while it switches its voltages on or
// off or refreshes the panel. If the voltages are already on, a command to
// switch them on does not change BUSY.
class Controller {
 public:
  Controller() {
    idf::Hw() = {};
    idf::Hw().pinLevel = [this](int pin) { return pin != kBusy || !busy; };
    idf::Hw().pinChanged = [this](int pin, bool high) {
      if (pin == kReset && !high) {
        ++resets;
        busy = false;
        voltagesOn = false;
      }
    };
    idf::Hw().spiSent = [this](std::span<const std::uint8_t> bytes) {
      EXPECT_FALSE(idf::Driven(kSelect));
      EXPECT_FALSE(busy) << "the controller would lose this";
      if (!idf::Driven(kDataNotCommand)) {
        sent.push_back({.command = bytes.front(), .data = {}});
        Work(bytes.front());
      } else if (!sent.empty()) {
        sent.back().data.insert(sent.back().data.end(), bytes.begin(), bytes.end());
      }
    };
  }
  ~Controller() { idf::Hw() = {}; }
  Controller(const Controller&) = delete;
  Controller& operator=(const Controller&) = delete;

  std::vector<std::uint8_t> Commands() const {
    std::vector<std::uint8_t> commands;
    commands.reserve(sent.size());
    for (const Sent& one : sent) {
      commands.push_back(one.command);
    }
    return commands;
  }
  // Returns the commands that make the controller busy, and the first byte of
  // the interval that the driver sends with each waveform.
  std::vector<std::uint8_t> Steps() const {
    std::vector<std::uint8_t> steps;
    for (const Sent& one : sent) {
      if (one.command == kPowerOn || one.command == kRefresh || one.command == kPowerOff) {
        steps.push_back(one.command);
      } else if (one.command == kVcomDataInterval && !one.data.empty()) {
        steps.push_back(one.data.front());
      }
    }
    return steps;
  }

  bool busy = false;
  bool voltagesOn = false;
  unsigned resets = 0;
  std::vector<std::uint8_t> ignores;         // The commands that the controller ignores.
  std::uint64_t beginsAfterUs = 20;          // The time from a command until BUSY falls.
  std::uint64_t switchingUs = kSwitchingUs;  // The time from a command until the voltages are on or off.
  std::vector<Sent> sent;

  static constexpr std::uint64_t kSwitchingUs = 45'000;
  static constexpr std::uint64_t kRefreshUs = 400'000;

 private:
  void Work(std::uint8_t command) {
    if ((command != kPowerOn && command != kRefresh && command != kPowerOff) ||
        std::ranges::find(ignores, command) != ignores.end() || (command == kPowerOn && voltagesOn)) {
      return;
    }
    const unsigned run = resets;
    idf::After(beginsAfterUs, [this, run] { busy = busy || run == resets; });
    idf::After(command == kRefresh ? kRefreshUs : switchingUs, [this, run, command] {
      if (run == resets) {
        busy = false;
        if (command != kRefresh) {
          voltagesOn = command == kPowerOn;
        }
        idf::Interrupt(kBusy);
      }
    });
  }
};

// This is longer than the driver's wait for a command to begin, and far shorter
// than its wait for a command to end.
constexpr std::uint64_t kSoonUs = 25'000;

class X3Display : public ::testing::Test {
 protected:
  void TearDown() override {
    panel.Stop();
    board = Board::kX3;
  }

 public:
  void Start() {
    ASSERT_TRUE(panel.Start());
    controller.sent.clear();
    controller.resets = 0;
  }

  // Runs the panel until it is idle, and returns how long that took.
  std::uint64_t Settle() {
    const std::uint64_t from = idf::NowUs();
    while (panel.Busy() && idf::NowUs() - from < 60'000'000) {
      idf::WaitUs(1'000);
    }
    return idf::NowUs() - from;
  }

  // Shows an image with a fast refresh, which leaves the voltages on.
  void ShowOnce() {
    ASSERT_TRUE(panel.StartRefresh(core::RefreshMode::kFast, AfterRefresh::kStayPowered));
    Settle();
    ASSERT_FALSE(panel.Failed());
    controller.sent.clear();
  }

  // Never freed, because the controller's last events may run after the test.
  Controller& controller = *new Controller;
  PlaneController& panel = X3Panel();
};

// This test must be the first, because the driver sets up its pins when it
// first starts in a run.
TEST_F(X3Display, LeavesTheControllerOfAnotherBoardAloneAndDeselected) {
  board = Board::kX4;
  EXPECT_FALSE(panel.Start());
  EXPECT_TRUE(controller.sent.empty());
  EXPECT_EQ(controller.resets, 0U);
  EXPECT_TRUE(idf::IsOutput(kSelect));
  EXPECT_TRUE(idf::Driven(kSelect));
}

TEST_F(X3Display, FillsBothPlanesWithWhiteWhenItStarts) {
  ASSERT_TRUE(panel.Start());
  EXPECT_EQ(controller.resets, 1U);
  const std::vector<std::uint8_t> white(kRowBytes * kRows, 0xFF);
  ASSERT_GE(controller.sent.size(), 4U);
  const auto planes = std::span(controller.sent).last(4);
  EXPECT_EQ(planes[0], (Sent{.command = kWriteOldPlane, .data = white}));
  EXPECT_EQ(planes[1], (Sent{.command = kDataStop, .data = {}}));
  EXPECT_EQ(planes[2], (Sent{.command = kWriteNewPlane, .data = white}));
  EXPECT_EQ(planes[3], (Sent{.command = kDataStop, .data = {}}));
}

TEST_F(X3Display, MakesAFullRefreshOfTheHalfWaveformAndThenTheFullOne) {
  Start();
  ASSERT_TRUE(panel.StartRefresh(core::RefreshMode::kFull, AfterRefresh::kPowerOff));
  Settle();
  EXPECT_EQ(controller.Steps(), (std::vector<std::uint8_t>{kPowerOn, 0xA9, kRefresh, 0x29, kRefresh, kPowerOff}));
}

TEST_F(X3Display, SwitchesTheVoltagesOnOnlyWhenTheyAreOff) {
  Start();
  ASSERT_TRUE(panel.StartRefresh(core::RefreshMode::kFast, AfterRefresh::kStayPowered));
  Settle();
  ASSERT_TRUE(panel.StartRefresh(core::RefreshMode::kFast, AfterRefresh::kStayPowered));
  Settle();
  EXPECT_EQ(controller.Steps(), (std::vector<std::uint8_t>{kPowerOn, 0x29, kRefresh, 0x29, kRefresh}));
}

TEST_F(X3Display, SendsAWindowsRowsInReverseAndLeavesTheWindow) {
  Start();
  // The window has three rows of five bytes, from row 10 and byte 2. Its 15
  // bytes are not a whole number of words.
  std::array<std::uint8_t, 15> pixels{};
  for (std::size_t i = 0; i < pixels.size(); ++i) {
    pixels.at(i) = static_cast<std::uint8_t>(i);
  }
  ASSERT_TRUE(panel.WriteWindow(DisplayPlane::kNew, {.firstRow = 10, .rows = 3, .firstByte = 2, .bytes = 5}, pixels));
  EXPECT_EQ(controller.Commands(),
            (std::vector<std::uint8_t>{kPartialIn, kPartialWindow, kWriteNewPlane, kPartialOut}));
  // The window is columns 16 to 55, and rows 528 - 1 - 12 to 528 - 1 - 10.
  EXPECT_EQ(controller.sent.at(1).data,
            (std::vector<std::uint8_t>{0x00, 0x10, 0x00, 0x37, 0x02, 0x03, 0x02, 0x05, 0x01}));
  EXPECT_EQ(controller.sent.at(2).data, (std::vector<std::uint8_t>{10, 11, 12, 13, 14, 5, 6, 7, 8, 9, 0, 1, 2, 3, 4}));
}

TEST_F(X3Display, FailsSoonAfterARefreshThatTheControllerNeverBegins) {
  for (const core::RefreshMode mode : {core::RefreshMode::kFull, core::RefreshMode::kHalf, core::RefreshMode::kFast}) {
    Start();
    controller.ignores = {kRefresh};
    ASSERT_TRUE(panel.StartRefresh(mode, AfterRefresh::kPowerOff));
    EXPECT_LT(Settle(), Controller::kSwitchingUs + kSoonUs);
    EXPECT_FALSE(panel.Busy());
    EXPECT_TRUE(panel.Failed());
    EXPECT_EQ(controller.Steps().size(), 3U) << "nothing follows the refresh";
    controller.ignores.clear();
    panel.Stop();
  }
}

TEST_F(X3Display, RejectsARefreshOrAGrayPassThatNeverBeginsWithTheVoltagesOn) {
  Start();
  ShowOnce();
  controller.ignores = {kRefresh};
  const std::uint64_t from = idf::NowUs();
  EXPECT_FALSE(panel.StartRefresh(core::RefreshMode::kFast, AfterRefresh::kStayPowered));
  EXPECT_FALSE(panel.StartGrayRefresh(AfterRefresh::kPowerOff));
  EXPECT_FALSE(panel.Busy());
  EXPECT_LT(idf::NowUs() - from, 2 * kSoonUs);
}

TEST_F(X3Display, FailsIfTheControllerNeverBeginsTheSecondPartOfAFullRefresh) {
  Start();
  ASSERT_TRUE(panel.StartRefresh(core::RefreshMode::kFull, AfterRefresh::kPowerOff));
  while (controller.Steps().size() < 3) {
    ASSERT_TRUE(panel.Busy());
    idf::WaitUs(1'000);
  }
  controller.ignores = {kRefresh};
  EXPECT_LT(Settle(), Controller::kRefreshUs + kSoonUs);
  EXPECT_TRUE(panel.Failed());
  EXPECT_EQ(controller.Steps(), (std::vector<std::uint8_t>{kPowerOn, 0xA9, kRefresh, 0x29, kRefresh}));
}

TEST_F(X3Display, FailsIfTheControllerNeverBeginsToSwitchTheVoltagesOff) {
  Start();
  controller.ignores = {kPowerOff};
  ASSERT_TRUE(panel.StartRefresh(core::RefreshMode::kFast, AfterRefresh::kPowerOff));
  EXPECT_LT(Settle(), Controller::kSwitchingUs + Controller::kRefreshUs + kSoonUs);
  EXPECT_TRUE(panel.Failed());
  EXPECT_TRUE(controller.voltagesOn);

  const std::uint64_t from = idf::NowUs();
  EXPECT_FALSE(panel.PowerOff());
  EXPECT_LT(idf::NowUs() - from, kSoonUs);
}

TEST_F(X3Display, FailsSoonIfTheControllerAnswersNothing) {
  Start();
  controller.ignores = {kPowerOn, kRefresh, kPowerOff};
  ASSERT_TRUE(panel.StartRefresh(core::RefreshMode::kFast, AfterRefresh::kPowerOff));
  EXPECT_LT(Settle(), 2 * kSoonUs);
  EXPECT_TRUE(panel.Failed());
}

// The driver assumes that the voltages are off, but the controller has them on.
TEST_F(X3Display, RefreshesAtOnceIfTheVoltagesWereAlreadyOn) {
  for (const core::RefreshMode mode : {core::RefreshMode::kFull, core::RefreshMode::kFast}) {
    Start();
    controller.voltagesOn = true;
    ASSERT_TRUE(panel.StartRefresh(mode, AfterRefresh::kPowerOff));
    const std::uint64_t refreshes = mode == core::RefreshMode::kFull ? 2 : 1;
    EXPECT_LT(Settle(), kSoonUs + (refreshes * (Controller::kRefreshUs + 1'000)) + Controller::kSwitchingUs);
    EXPECT_FALSE(panel.Failed());
    EXPECT_EQ(controller.Steps().back(), kPowerOff);
    EXPECT_FALSE(controller.voltagesOn);
    panel.Stop();
  }
}

TEST_F(X3Display, GoesOnAsSoonAsTheControllerBegins) {
  Start();
  ShowOnce();
  const std::uint64_t from = idf::NowUs();
  ASSERT_TRUE(panel.StartRefresh(core::RefreshMode::kFast, AfterRefresh::kStayPowered));
  EXPECT_LE(idf::NowUs() - from, controller.beginsAfterUs + 5);
}

TEST_F(X3Display, WaitsForACommandThatBeginsLate) {
  Start();
  controller.beginsAfterUs = 15'000;
  ASSERT_TRUE(panel.StartRefresh(core::RefreshMode::kFast, AfterRefresh::kPowerOff));
  Settle();
  EXPECT_FALSE(panel.Failed());
  EXPECT_EQ(controller.Steps(), (std::vector<std::uint8_t>{kPowerOn, 0x29, kRefresh, kPowerOff}));
}

TEST_F(X3Display, AcceptsASwitchOffThatIsOverBeforeTheDriverLooks) {
  Start();
  ShowOnce();
  controller.beginsAfterUs = 1;
  controller.switchingUs = 3;
  EXPECT_TRUE(panel.PowerOff());
  EXPECT_LT(Settle(), kSoonUs);
  EXPECT_FALSE(panel.Failed());

  controller.switchingUs = Controller::kSwitchingUs;
  ShowOnce();
  controller.switchingUs = 3;
  const std::uint64_t from = idf::NowUs();
  EXPECT_TRUE(panel.Sleep());
  EXPECT_LT(idf::NowUs() - from, kSoonUs);
}

TEST_F(X3Display, RefreshesAgainAfterAFailureAndTheNextStart) {
  Start();
  controller.ignores = {kRefresh};
  ASSERT_TRUE(panel.StartRefresh(core::RefreshMode::kFast, AfterRefresh::kPowerOff));
  Settle();
  ASSERT_TRUE(panel.Failed());
  controller.ignores.clear();
  panel.Stop();
  EXPECT_EQ(controller.resets, 1U);

  Start();
  EXPECT_FALSE(panel.Failed());
  ASSERT_TRUE(panel.StartRefresh(core::RefreshMode::kHalf, AfterRefresh::kPowerOff));
  Settle();
  EXPECT_FALSE(panel.Failed());
  EXPECT_EQ(controller.Steps(), (std::vector<std::uint8_t>{kPowerOn, 0xA9, kRefresh, kPowerOff}));
}

TEST_F(X3Display, GoesToSleepOnceTheVoltagesAreOff) {
  Start();
  ShowOnce();
  const std::uint64_t from = idf::NowUs();
  EXPECT_TRUE(panel.Sleep());
  EXPECT_FALSE(controller.voltagesOn);
  EXPECT_GE(idf::NowUs() - from, Controller::kSwitchingUs);
  EXPECT_LT(idf::NowUs() - from, Controller::kSwitchingUs + kSoonUs);
  EXPECT_EQ(controller.sent,
            (std::vector<Sent>{{.command = kPowerOff, .data = {}}, {.command = kDeepSleep, .data = {0xA5}}}));
}

TEST_F(X3Display, GoesToSleepEvenIfTheControllerNeverSwitchesTheVoltagesOff) {
  Start();
  ShowOnce();
  controller.ignores = {kPowerOff};
  const std::uint64_t from = idf::NowUs();
  EXPECT_TRUE(panel.Sleep());
  EXPECT_LT(idf::NowUs() - from, kSoonUs);
  EXPECT_EQ(controller.sent,
            (std::vector<Sent>{{.command = kPowerOff, .data = {}}, {.command = kDeepSleep, .data = {0xA5}}}));
}

}  // namespace

Board FindBoard() noexcept { return board; }
bool StartSharedSpiBus() noexcept { return true; }

}  // namespace bn::hw
