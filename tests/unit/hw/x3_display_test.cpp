#include <driver/gpio.h>
#include <gtest/gtest.h>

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

// The X3's panel driver, compiled as the firmware compiles it (idf_model.h),
// over a model of the panel's controller that records every command with its
// bytes. The driver that it shares with the Eegoread A4 (hw/parts/uc82xx.h) is
// tested through both boards.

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

// The controller: BUSY low while it switches its voltages on or off or
// refreshes the panel.
class Controller {
 public:
  Controller() {
    idf::Hw() = {};
    idf::Hw().pinLevel = [this](int pin) { return pin != kBusy || !busy; };
    idf::Hw().pinChanged = [this](int pin, bool high) {
      if (pin == kReset && !high) {
        ++resets;
        busy = false;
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
  // The commands that make the controller busy, and the first byte of the
  // interval that goes with each waveform.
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
  unsigned resets = 0;
  bool ignoresPowerOff = false;
  std::vector<Sent> sent;

 private:
  void Work(std::uint8_t command) {
    if (command != kPowerOn && command != kRefresh && (command != kPowerOff || ignoresPowerOff)) {
      return;
    }
    const unsigned run = resets;
    idf::After(20, [this, run] { busy = busy || run == resets; });
    idf::After(command == kRefresh ? 400'000 : 45'000, [this, run] {
      if (run == resets) {
        busy = false;
        idf::Interrupt(kBusy);
      }
    });
  }
};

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

  void Settle() {
    const std::uint64_t from = idf::NowUs();
    while (panel.Busy() && idf::NowUs() - from < 5'000'000) {
      idf::WaitUs(10'000);
    }
  }

  // The model outlives the controller's last events.
  Controller& controller = *new Controller;
  PlaneController& panel = X3Panel();
};

// This comes first: once the driver has started in a run, its pins are set up.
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
  // Three rows of five bytes, from row 10 and byte 2. The driver sends 15
  // bytes, which is no whole number of words.
  std::array<std::uint8_t, 15> pixels{};
  for (std::size_t i = 0; i < pixels.size(); ++i) {
    pixels.at(i) = static_cast<std::uint8_t>(i);
  }
  ASSERT_TRUE(panel.WriteWindow(DisplayPlane::kNew, {.firstRow = 10, .rows = 3, .firstByte = 2, .bytes = 5}, pixels));
  EXPECT_EQ(controller.Commands(),
            (std::vector<std::uint8_t>{kPartialIn, kPartialWindow, kWriteNewPlane, kPartialOut}));
  // Columns 16 to 55, and rows 528 - 1 - 12 to 528 - 1 - 10.
  EXPECT_EQ(controller.sent.at(1).data,
            (std::vector<std::uint8_t>{0x00, 0x10, 0x00, 0x37, 0x02, 0x03, 0x02, 0x05, 0x01}));
  EXPECT_EQ(controller.sent.at(2).data, (std::vector<std::uint8_t>{10, 11, 12, 13, 14, 5, 6, 7, 8, 9, 0, 1, 2, 3, 4}));
}

TEST_F(X3Display, GoesToSleepEvenIfTheControllerNeverReportsTheVoltagesOff) {
  Start();
  ASSERT_TRUE(panel.StartRefresh(core::RefreshMode::kFast, AfterRefresh::kStayPowered));
  Settle();
  controller.ignoresPowerOff = true;
  controller.sent.clear();
  EXPECT_TRUE(panel.Sleep());
  EXPECT_EQ(controller.sent,
            (std::vector<Sent>{{.command = kPowerOff, .data = {}}, {.command = kDeepSleep, .data = {0xA5}}}));
}

}  // namespace

Board FindBoard() noexcept { return board; }
bool StartSharedSpiBus() noexcept { return true; }

}  // namespace bn::hw
