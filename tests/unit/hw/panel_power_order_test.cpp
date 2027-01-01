#include <driver/gpio.h>
#include <driver/i2c_master.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "core/clock.h"
#include "core/display.h"
#include "core/frame.h"
#include "device_config.h"
#include "devices.h"
#include "esp32/bare_i2c_pins.h"
#include "esp32/board_clock.h"
#include "esp32/bring_up.h"
#include "esp32/crash_action.h"
#include "hw/level_panel.h"
#include "idf_model.h"
#include "metalio4plus/board.h"
#include "metalio4plus/panel.h"
#include "metalio4plus/panel_lines.h"
#include "papers3/board.h"
#include "papers3/panel.h"
#include "parts/tps65185.h"
#include "s3panel/panel_bus.h"
#include "s3panel/panel_controller.h"
#include "stream_fakes.h"
#include "t5/board.h"
#include "t5/first_light.h"
#include "t5/panel_bus.h"
#include "t5/panel_controller.h"
#include "tps65185_model.h"
#include "trace_fakes.h"

// A whole refresh of the T5, of the Metalio E-Ink 4 Plus and of the PaperS3,
// from each board's own code as the firmware compiles it (idf_model.h), over a
// model of the TPS65185 that the first two have. The tests record each write
// to the chip and each change of its lines and the panel's OE (XOE) and MODE,
// or of the PaperS3's two power pins, in order. They also stop the bus in the
// middle of a refresh, of the Metalio's measurement of VCOM and of the T5's
// first light.
//
// The tests stand in for each board's board.cpp, so that one program can be in
// each board in turn. The PaperS3's is compiled too, with its board under
// another name (tests/CMakeLists.txt), for what it does as it finds the board
// and in a crash.

namespace bn::hw {

// The PaperS3 as its own board.cpp finds it.
extern const I2cBoard kBuiltPaperS3Board;

namespace {

namespace idf = test::idf;
using Steps = std::vector<std::string>;

// The board that the running test stands for, and its power chip.
enum class Board : std::uint8_t { kNone, kT5, kMetalio4Plus, kPaperS3 };
Board board = Board::kNone;
test::Tps65185Model* chip = nullptr;
unsigned t5Outputs = 0;
unsigned metalioPort = 0;
// How many rows have been sent since the last step.
std::size_t rows = 0;
// How many of the next changes the T5's expander loses.
unsigned refusals = 0;
// If set, the T5's expander raises OE without acknowledging the change, and
// loses this many changes after it.
std::optional<unsigned> refusalsAfterOe;
// Whether a line of the T5's panel floated while OE was high, and whether the
// bus still drove the lines when OE last fell.
bool floatedWithOeHigh = false;
bool oeFellOnTheBus = false;
// When the panel's drivers were last switched off: OE or XOE went low, or the
// PaperS3's high voltages.
std::uint64_t driversOffAtUs = 0;
// What the Metalio's keys read next: 0 for a line whose key is down. Each
// press is read once.
std::uint8_t keys = 0xFF;
// What the PaperS3's board.cpp has the crash handler do first.
void (*crashAction)() noexcept = nullptr;
// Whether the T5's user key is down. It goes down and up again at each read,
// so first light finds a press whenever it waits for one.
bool t5KeyDown = false;

void Note(const std::string& step) {
  if (step == "OE low" || step == "XOE low" || step == "boost low") {
    driversOffAtUs = idf::NowUs();
  }
  if (rows > 0) {
    chip->steps.emplace_back("rows");
    rows = 0;
  }
  chip->steps.push_back(step);
}

std::string Level(const char* line, bool high) { return std::string(line) + (high ? " high" : " low"); }

constexpr std::array kBoards{Board::kT5, Board::kMetalio4Plus, Board::kPaperS3};

S3PanelController& PanelOf(Board of) {
  switch (of) {
    case Board::kT5:
      return T5Panel();
    case Board::kMetalio4Plus:
      return Metalio4PlusPanel();
    case Board::kPaperS3:
    case Board::kNone:
      break;
  }
  return PaperS3Panel();
}

class ModelClock final : public core::Clock {
 public:
  std::uint64_t NowUs() noexcept override { return idf::NowUs(); }
};

// A white page, in one strip.
class Blank final : public core::PanelPicture {
 public:
  explicit Blank(core::DisplaySize size) : size_(size), pixels_(std::size_t{size.width} / 8 * size.height, 0xFF) {}
  std::uint32_t Levels() const noexcept override { return 2; }
  std::size_t StripCount() const noexcept override { return 1; }
  core::PanelRect StripRect(std::size_t /*index*/) const noexcept override {
    return {.firstRow = 0, .rows = size_.height, .firstColumn = 0, .columns = size_.width};
  }
  std::span<const std::uint8_t> Strip(std::size_t /*index*/) noexcept override { return pixels_; }

 private:
  core::DisplaySize size_;
  std::vector<std::uint8_t> pixels_;
};

// Shows `page` with a fast refresh, or whatever the panel makes instead.
void Show(LevelPanel& panel, core::PanelPicture& page) {
  ASSERT_TRUE(panel.Show(page, core::RefreshMode::kFast, 0));
  const std::uint64_t asked = idf::NowUs();
  while (panel.Busy() && !panel.Failed()) {
    ASSERT_LT(idf::NowUs() - asked, 10'000'000U) << "the refresh does not end";
    panel.Tick(idf::NowUs());
    idf::WaitUs(1'000);
  }
}

class PanelPowerOrder : public ::testing::Test {
 protected:
  void SetUp() override {
    chip = &model;
    rows = 0;
    refusals = 0;
    refusalsAfterOe.reset();
    floatedWithOeHigh = false;
    oeFellOnTheBus = false;
    idf::Hw() = {};
    idf::Hw().rowSent = [](std::span<const std::uint8_t> /*row*/) {
      ++rows;
      return 15;
    };
    idf::Hw().i2cWrite = [this](std::uint8_t reg, std::uint8_t value) {
      model.nowUs = idf::NowUs();
      return model.Write(reg, value);
    };
    idf::Hw().i2cRead = [this](std::uint8_t reg, std::uint8_t& value) {
      model.nowUs = idf::NowUs();
      return model.Read(reg, value);
    };
    idf::Hw().pinChanged = [](int pin, bool high) {
      if (board == Board::kMetalio4Plus && pin == GPIO_NUM_18) {
        Note(Level("XOE", high));
      } else if (board == Board::kMetalio4Plus && pin == GPIO_NUM_19) {
        Note(Level("MODE", high));
      } else if (board == Board::kPaperS3 && pin == GPIO_NUM_45) {
        Note(Level("logic", high));
      } else if (board == Board::kPaperS3 && pin == GPIO_NUM_46) {
        Note(Level("boost", high));
      }
    };
    idf::Hw().pinLetGo = [](int /*pin*/) {
      floatedWithOeHigh = floatedWithOeHigh || (t5Outputs & kT5OutputEnable) != 0;
    };
  }
  void TearDown() override {
    idf::EndRows();
    EXPECT_TRUE(S3PanelBus::Reclaim());
    idf::Hw() = {};
    board = Board::kNone;
    chip = nullptr;
  }

 public:
  // The bus stops at the `row`th row from now, which is out only after 5 s.
  static void StopTheBusAt(std::size_t row, std::uint64_t& stoppedAtUs) {
    idf::Hw().rowSent = [row, sent = std::size_t{0}, &stoppedAtUs](std::span<const std::uint8_t> /*row*/) mutable {
      ++rows;
      if (sent++ != row) {
        return 15;
      }
      stoppedAtUs = idf::NowUs();
      return 5'000'000;
    };
  }
  static void LetTheBusGoOn() {
    idf::Hw().rowSent = [](std::span<const std::uint8_t> /*row*/) {
      ++rows;
      return 15;
    };
    idf::WaitUs(6'000'000);
  }

  // The changes that switch the T5's drivers off: MODE once, and OE until the
  // expander accepts it.
  static constexpr unsigned kDriverChanges = 1 + Tps65185::kLowerTries;
  static void LoseChangesAfterTheFrames(unsigned changes) {
    idf::Hw().rowSent = [changes](std::span<const std::uint8_t> /*row*/) {
      ++rows;
      refusals = changes;
      return 15;
    };
  }

  Steps Refresh(S3PanelController& panel) {
    EXPECT_TRUE(panel.Start());
    model.steps.clear();
    EXPECT_TRUE(panel.StartRefresh(core::RefreshMode::kFast));
    while (panel.Busy()) {
      idf::WaitUs(10'000);
    }
    EXPECT_TRUE(panel.LastSent());
    EXPECT_TRUE(panel.Sleep());
    EXPECT_FALSE(model.RailsUp());
    EXPECT_FALSE(model.vcomDrivenWithoutRails);
    return model.steps;
  }

  test::Tps65185Model model;
};

TEST_F(PanelPowerOrder, LeavesThePinsAloneWhenNoBoardMatches) {
  ASSERT_EQ(board, Board::kNone);
  EXPECT_FALSE(T5Panel().Start());
  EXPECT_FALSE(PaperS3Panel().Start());
  EXPECT_FALSE(Metalio4PlusPanel().Start());
  // Stand in for another board using GPIO0 as an output. Even the
  // first-light check must leave its direction untouched.
  gpio_set_direction(GPIO_NUM_0, GPIO_MODE_OUTPUT);
  RunT5FirstLight();
  EXPECT_TRUE(idf::IsOutput(GPIO_NUM_0));
  gpio_set_direction(GPIO_NUM_0, GPIO_MODE_INPUT);
  EXPECT_TRUE(model.steps.empty());
}

TEST_F(PanelPowerOrder, DrivesTheT5sPanelOnlyBetweenTheVoltagesUpAndDown) {
  board = Board::kT5;
  EXPECT_EQ(Refresh(T5Panel()), (Steps{"lines WAKEUP", "read 10",     "write 03 8A",
                                       "read 04",      "write 04 04", "read 03",
                                       "read 04",      "read 08",     "write 0D 80",
                                       "read 08",      "read 00",     "lines WAKEUP PWRUP",
                                       "write 01 3F",  "read 0F",     "lines WAKEUP PWRUP VCOM_CTRL",
                                       "OE high",      "MODE high",   "rows",
                                       "MODE low",     "OE low",      "lines WAKEUP PWRUP",
                                       "lines WAKEUP", "read 0F",     "lines low"}));
  EXPECT_EQ(t5Outputs, 0U);
}

TEST_F(PanelPowerOrder, DrivesTheMetalio4PlussPanelOnlyBetweenTheVoltagesUpAndDown) {
  board = Board::kMetalio4Plus;
  EXPECT_EQ(Refresh(Metalio4PlusPanel()),
            (Steps{"lines WAKEUP", "read 10", "write 03 78", "read 04", "write 04 04", "lines WAKEUP PWRUP",
                   "write 01 3F", "read 0F", "lines WAKEUP PWRUP VCOM_CTRL", "XOE high", "MODE high", "rows",
                   "MODE low", "XOE low", "lines WAKEUP PWRUP", "lines WAKEUP", "read 0F", "lines low"}));
  EXPECT_EQ(metalioPort, 0U);
  // Low by then, XOE, MODE and the border stay low while the chip sleeps.
  for (const int pin : {GPIO_NUM_18, GPIO_NUM_19, GPIO_NUM_37}) {
    EXPECT_TRUE(idf::KeptThroughSleep(pin)) << pin;
  }
}

TEST_F(PanelPowerOrder, DrivesThePaperS3sPanelOnlyBetweenTheVoltagesUpAndDown) {
  board = Board::kPaperS3;
  EXPECT_EQ(Refresh(PaperS3Panel()), (Steps{"logic high", "boost high", "rows", "boost low", "logic low"}));
}

// Light and dark on a page depend on how far the voltages have risen as its
// first frame goes out.
TEST_F(PanelPowerOrder, GivesThePaperS3sHighVoltagesTheSameTimeToRiseWhereverTheTickFalls) {
  constexpr std::uint64_t kTickUs = 10'000;
  board = Board::kPaperS3;
  S3PanelController& panel = PaperS3Panel();
  for (const std::uint64_t intoTickUs : {0U, 2'500U, 5'000U, 9'000U, 9'800U, 9'899U, 9'900U}) {
    SCOPED_TRACE(intoTickUs);
    std::uint64_t boostUs = 0;
    std::uint64_t firstRowUs = 0;
    idf::Hw().pinChanged = [&boostUs](int pin, bool high) {
      boostUs = pin == GPIO_NUM_46 && high ? idf::NowUs() : boostUs;
    };
    idf::Hw().rowSent = [&firstRowUs](std::span<const std::uint8_t> /*row*/) {
      firstRowUs = firstRowUs == 0 ? idf::NowUs() : firstRowUs;
      return 15;
    };
    ASSERT_TRUE(panel.Start());
    idf::WaitUs(2 * kTickUs + intoTickUs - (idf::NowUs() % kTickUs));
    ASSERT_TRUE(panel.StartRefresh(core::RefreshMode::kFast));
    while (panel.Busy()) {
      idf::WaitUs(10'000);
    }
    EXPECT_GE(firstRowUs - boostUs, 10'000U);
    EXPECT_LE(firstRowUs - boostUs, 10'100U);
  }
}

TEST_F(PanelPowerOrder, SwitchesThePaperS3sPanelOffAsItFindsTheBoardAndInACrash) {
  board = Board::kPaperS3;
  // The last run stopped in a refresh, and a restart of the processor leaves
  // the pins as they were.
  gpio_set_level(GPIO_NUM_45, 1);
  gpio_set_level(GPIO_NUM_46, 1);
  model.steps.clear();
  std::uint64_t boostLowUs = 0;
  std::uint64_t logicLowUs = 0;
  idf::Hw().pinChanged = [&, note = idf::Hw().pinChanged](int pin, bool high) {
    note(pin, high);
    boostLowUs = pin == GPIO_NUM_46 ? idf::NowUs() : boostLowUs;
    logicLowUs = pin == GPIO_NUM_45 ? idf::NowUs() : logicLowUs;
  };
  idf::Hw().i2cRead = [](std::uint8_t /*reg*/, std::uint8_t& value) {
    value = 0x24;  // The motion sensor's chip ID, and 24 seconds on the clock.
    return true;
  };
  ASSERT_TRUE(kBuiltPaperS3Board.Found());
  EXPECT_EQ(model.steps, (Steps{"boost low", "logic low"}));
  EXPECT_GE(logicLowUs - boostLowUs, 10U);

  ASSERT_NE(crashAction, nullptr);
  S3PanelController& panel = PaperS3Panel();
  ASSERT_TRUE(panel.Start());
  model.steps.clear();
  bool lowAfterCrash = false;
  idf::Hw().rowSent = [&, sent = std::size_t{0}](std::span<const std::uint8_t> /*row*/) mutable {
    ++rows;
    if (++sent == 1'000) {
      crashAction();
      lowAfterCrash = !idf::Driven(GPIO_NUM_45) && !idf::Driven(GPIO_NUM_46);
      EXPECT_EQ(model.steps, (Steps{"logic high", "boost high", "rows", "boost low", "logic low"}));
      EXPECT_GE(logicLowUs - boostLowUs, 10U);
    }
    return 15;
  };
  ASSERT_TRUE(panel.StartRefresh(core::RefreshMode::kFast));
  while (panel.Busy()) {
    idf::WaitUs(10'000);
  }
  EXPECT_TRUE(lowAfterCrash);
}

TEST_F(PanelPowerOrder, SwitchesOffInTheUsualOrderSoonAfterTheBusStops) {
  for (const Board tried : kBoards) {
    board = tried;
    SCOPED_TRACE(static_cast<int>(tried));
    S3PanelController& panel = PanelOf(tried);
    const Steps whole = Refresh(panel);
    ASSERT_TRUE(panel.Start());
    std::uint64_t stoppedAtUs = 0;
    StopTheBusAt(1'000, stoppedAtUs);
    model.steps.clear();
    ASSERT_TRUE(panel.StartRefresh(core::RefreshMode::kFast));
    idf::WaitUs(1'000'000);
    ASSERT_FALSE(panel.Busy());
    EXPECT_FALSE(panel.LastSent());
    EXPECT_EQ(model.steps, whole);
    EXPECT_FALSE(model.RailsUp());
    // Nine waits of a millisecond, with a row's time before each.
    EXPECT_LE(driversOffAtUs - stoppedAtUs, 9'600U);
    LetTheBusGoOn();
  }
}

TEST_F(PanelPowerOrder, DrivesEveryPixelInTheRefreshAfterOneThatTheBusCutShort) {
  for (const Board tried : kBoards) {
    board = tried;
    SCOPED_TRACE(static_cast<int>(tried));
    ModelClock clock;
    LevelPanel panel(PanelOf(tried), clock);
    ASSERT_TRUE(panel.Start());
    Blank page(panel.Size());
    Show(panel, page);
    EXPECT_EQ(panel.LastShow().mode, core::RefreshMode::kHalf);
    Show(panel, page);
    EXPECT_EQ(panel.LastShow().mode, core::RefreshMode::kFast);

    std::uint64_t stoppedAtUs = 0;
    StopTheBusAt(1'000, stoppedAtUs);
    Show(panel, page);
    EXPECT_TRUE(panel.Failed());

    // While the bus holds the row, no voltage comes up.
    idf::WaitUs(1'000'000);
    model.steps.clear();
    ASSERT_TRUE(panel.Start());
    Show(panel, page);
    EXPECT_TRUE(panel.Failed());
    EXPECT_EQ(model.steps, Steps{});

    LetTheBusGoOn();
    ASSERT_TRUE(panel.Start());
    Show(panel, page);
    EXPECT_FALSE(panel.Failed());
    EXPECT_EQ(panel.LastShow().mode, core::RefreshMode::kHalf);
    EXPECT_TRUE(panel.Sleep());
  }
}

TEST_F(PanelPowerOrder, EndsTheMeasurementOfVcomSoonAfterTheBusStops) {
  board = Board::kMetalio4Plus;
  keys = static_cast<std::uint8_t>(0xFFU & ~unsigned{kKeyVolumeUp});
  std::uint64_t stoppedAtUs = 0;
  StopTheBusAt(1'000, stoppedAtUs);
  MeasureMetalio4PlusVcom();
  EXPECT_GT(stoppedAtUs, 0U);
  EXPECT_LE(driversOffAtUs - stoppedAtUs, 9'600U);
  EXPECT_LE(idf::NowUs() - stoppedAtUs, 500'000U);
  EXPECT_FALSE(model.RailsUp());
  EXPECT_EQ(metalioPort, 0U);
}

TEST_F(PanelPowerOrder, BringsNoVoltageUpForARefreshWhileTheMeasurementOfVcomHoldsTheBus) {
  board = Board::kMetalio4Plus;
  S3PanelController& panel = Metalio4PlusPanel();
  const Steps whole = Refresh(panel);
  keys = static_cast<std::uint8_t>(0xFFU & ~unsigned{kKeyVolumeUp});
  std::uint64_t stoppedAtUs = 0;
  StopTheBusAt(1'000, stoppedAtUs);
  MeasureMetalio4PlusVcom();
  ASSERT_GT(stoppedAtUs, 0U);

  // The refresh has a bus of its own, but the chip has only one LCD unit.
  ASSERT_TRUE(panel.Start());
  model.steps.clear();
  ASSERT_TRUE(panel.StartRefresh(core::RefreshMode::kFast));
  while (panel.Busy()) {
    idf::WaitUs(10'000);
  }
  EXPECT_FALSE(panel.LastSent());
  EXPECT_EQ(model.steps, Steps{});

  LetTheBusGoOn();
  EXPECT_EQ(Refresh(panel), whole);
}

TEST_F(PanelPowerOrder, EndsFirstLightWithoutVoltagesOnceTheMeasurementOfVcomHoldsTheBus) {
  board = Board::kT5;
  std::uint64_t stoppedAtUs = 0;
  StopTheBusAt(1'000, stoppedAtUs);
  RunT5FirstLight();
  EXPECT_GT(stoppedAtUs, 0U);
  EXPECT_LE(driversOffAtUs - stoppedAtUs, 9'600U);
  // The voltages alone, and then the measurement: the step after them brings
  // no voltage up, and first light ends.
  EXPECT_EQ(std::ranges::count(model.steps, "write 01 3F"), 2);
  EXPECT_EQ(std::ranges::count(model.steps, "OE high"), 1);
  EXPECT_FALSE(model.RailsUp());
  EXPECT_EQ(t5Outputs, 0U);
}

TEST_F(PanelPowerOrder, EndsFirstLightWhenTheVoltagesDoNotComeUp) {
  board = Board::kT5;
  model.railsFail = true;
  RunT5FirstLight();
  // The first step alone: the measurement does not try them again.
  EXPECT_EQ(std::ranges::count(model.steps, "write 01 3F"), 1);
  EXPECT_FALSE(model.RailsUp());
  EXPECT_EQ(t5Outputs, 0U);
}

// The Metalio's refresh task logs while the loop sends the stream, so what it
// logs must be a frame of its own.
TEST_F(PanelPowerOrder, LogsAFailureOfTheMetalio4PlussVoltagesAsATextFrame) {
  board = Board::kMetalio4Plus;
  model.railsFail = true;
  const test::TraceFixture<4> trace;
  idf::Serial() = {};
  ASSERT_TRUE(Metalio4PlusPanel().Start());
  ASSERT_TRUE(Metalio4PlusPanel().StartRefresh(core::RefreshMode::kFast));
  while (Metalio4PlusPanel().Busy()) {
    idf::WaitUs(10'000);
  }
  EXPECT_TRUE(Metalio4PlusPanel().Sleep());

  const std::vector<test::StreamItem> items = test::ParseStream(idf::Serial().received);
  EXPECT_TRUE(std::ranges::all_of(
      items, [](const test::StreamItem& item) { return item.isFrame && item.type == core::FrameType::kText; }));
  EXPECT_TRUE(std::ranges::any_of(items, [](const test::StreamItem& item) {
    return item.Text().starts_with("Metalio 4 Plus: panel power failed: ");
  }));
}

TEST_F(PanelPowerOrder, LowersOeAndModeWithTheFirstLineWhenTheExpanderLostTheirChanges) {
  board = Board::kT5;
  ASSERT_TRUE(T5Panel().Start());
  // The expander loses every change after the frames that lowers MODE or OE,
  // and accepts the next.
  LoseChangesAfterTheFrames(kDriverChanges);
  ASSERT_TRUE(T5Panel().StartRefresh(core::RefreshMode::kFast));
  while (T5Panel().Busy()) {
    idf::WaitUs(10'000);
  }
  EXPECT_TRUE(T5Panel().Sleep());
  EXPECT_EQ(refusals, 0U);
  EXPECT_EQ(t5Outputs, 0U);
  EXPECT_FALSE(model.RailsUp());
  EXPECT_FALSE(floatedWithOeHigh);
}

TEST_F(PanelPowerOrder, LowersOeBeforeTheVoltagesWhenTheExpanderLosesTheFirstChanges) {
  board = Board::kT5;
  ASSERT_TRUE(T5Panel().Start());
  // Lost are the change that lowers MODE, and all but the last try at OE.
  LoseChangesAfterTheFrames(kDriverChanges - 1);
  model.steps.clear();
  ASSERT_TRUE(T5Panel().StartRefresh(core::RefreshMode::kFast));
  idf::WaitUs(1'000'000);
  EXPECT_TRUE(T5Panel().LastSent());
  const auto frames = std::ranges::find(model.steps, "rows");
  EXPECT_EQ(Steps(frames, model.steps.end()),
            (Steps{"rows", "OE low", "MODE low", "lines WAKEUP PWRUP", "lines WAKEUP", "read 0F", "lines low"}));
  EXPECT_TRUE(oeFellOnTheBus);
  EXPECT_FALSE(floatedWithOeHigh);
  EXPECT_FALSE(idf::IsOutput(kT5PanelPins.gateClock));
}

TEST_F(PanelPowerOrder, LetsNoLineOfTheT5sPanelGoWhileOeMayBeHigh) {
  board = Board::kT5;
  // The expander loses every change until the second power-down, a second
  // after the first, which tries each of its three.
  constexpr unsigned kLost = kDriverChanges + (3 * Tps65185::kLowerTries);
  for (const bool unanswered : {false, true}) {
    SCOPED_TRACE(unanswered);
    ASSERT_TRUE(T5Panel().Start());
    if (unanswered) {
      // OE rises, but the driver sees only that the change failed.
      refusalsAfterOe = kLost;
    } else {
      LoseChangesAfterTheFrames(kLost);
    }
    ASSERT_TRUE(T5Panel().StartRefresh(core::RefreshMode::kFast));
    idf::WaitUs(900'000);
    EXPECT_EQ(T5Panel().LastSent(), !unanswered);
    EXPECT_NE(t5Outputs & kT5OutputEnable, 0U);
    EXPECT_TRUE(idf::IsOutput(kT5PanelPins.gateClock));
    EXPECT_FALSE(idf::Driven(kT5PanelPins.gateClock));
    idf::WaitUs(2'000'000);
    EXPECT_EQ(refusals, 0U);
    EXPECT_EQ(t5Outputs, 0U);
    EXPECT_FALSE(floatedWithOeHigh);
    EXPECT_FALSE(idf::IsOutput(kT5PanelPins.gateClock));
    model.nowUs = idf::NowUs();
    EXPECT_FALSE(model.RailsUp());
    EXPECT_TRUE(T5Panel().Sleep());
    LetTheBusGoOn();
  }
}

}  // namespace

// The test can switch boards between refreshes. Each active board has a bus.
namespace {
i2c_master_bus_handle_t TestBus() noexcept {
  static std::byte made{};
  return reinterpret_cast<i2c_master_bus_handle_t>(&made);
}
int failedProbes = 0;
int successfulProbes = 0;
int lateProbes = 0;
int freedBuses = 0;
i2c_master_bus_handle_t Miss() noexcept {
  ++failedProbes;
  return nullptr;
}
i2c_master_bus_handle_t Find() noexcept {
  ++successfulProbes;
  return TestBus();
}
i2c_master_bus_handle_t FindAtTheLastProbe() noexcept {
  ++lateProbes;
  return lateProbes == 1 + I2cBoard::kMoreProbes ? TestBus() : nullptr;
}

TEST(I2cBoard, TakesNoLongerWhenTheFirstProbeFindsTheBoard) {
  const I2cBoard present{I2cBoard::DetectOnce<Find, GPIO_NUM_1, GPIO_NUM_2>};
  const std::uint64_t began = idf::NowUs();
  freedBuses = 0;
  EXPECT_TRUE(present.Found());
  EXPECT_EQ(present.Bus(), TestBus());
  EXPECT_EQ(successfulProbes, 1);
  EXPECT_EQ(freedBuses, 0);
  EXPECT_EQ(idf::NowUs(), began);
}

TEST(I2cBoard, FreesTheBusAndProbesAgainAfterAProbeThatFailed) {
  const I2cBoard present{I2cBoard::DetectOnce<FindAtTheLastProbe, GPIO_NUM_1, GPIO_NUM_2>};
  const std::uint64_t began = idf::NowUs();
  freedBuses = 0;
  EXPECT_TRUE(present.Found());
  EXPECT_EQ(present.Bus(), TestBus());
  EXPECT_EQ(lateProbes, 1 + I2cBoard::kMoreProbes);
  EXPECT_EQ(freedBuses, I2cBoard::kMoreProbes);
  EXPECT_EQ(idf::NowUs() - began, std::uint64_t{I2cBoard::kMoreProbes} * I2cBoard::kProbeAgainUs);
}

TEST(I2cBoard, StopsProbingABoardThatDoesNotMatch) {
  const I2cBoard missing{I2cBoard::DetectOnce<Miss, GPIO_NUM_1, GPIO_NUM_2>};
  EXPECT_FALSE(missing.Found());
  EXPECT_EQ(missing.Bus(), nullptr);
  EXPECT_EQ(failedProbes, 1 + I2cBoard::kMoreProbes);
}

}  // namespace

void FreeI2cPins(gpio_num_t /*data*/, gpio_num_t /*clock*/) noexcept { ++freedBuses; }

const I2cBoard kT5Board{[]() noexcept { return board == Board::kT5 || idf::InT5() ? TestBus() : nullptr; }};
const I2cBoard kMetalio4PlusBoard{
    []() noexcept { return board == Board::kMetalio4Plus || idf::InMetalio4Plus() ? TestBus() : nullptr; }};
const I2cBoard kPaperS3Board{[]() noexcept -> i2c_master_bus_handle_t {
  if (board != Board::kPaperS3 && !idf::InPaperS3()) {
    return nullptr;
  }
  // Another board may have used the same pins for something else.
  gpio_set_level(GPIO_NUM_45, 0);
  gpio_set_level(GPIO_NUM_46, 0);
  return TestBus();
}};

// What the PaperS3's board.cpp uses of the shared code for a board.
i2c_master_bus_handle_t NewBoardI2cBus(gpio_num_t /*data*/, gpio_num_t /*clock*/) noexcept { return TestBus(); }
bool I2cClockAnswers(i2c_master_bus_handle_t bus, std::uint8_t address) noexcept {
  std::uint8_t seconds = 0;
  return ReadI2cPart(bus, address, 0x02, &seconds, 1);
}
void SetCrashAction(void (*action)() noexcept) noexcept { crashAction = action; }
void LowerPinInCrash(gpio_num_t pin) noexcept { (void)gpio_set_level(pin, 0); }
void SayI2cAnswering(const char* /*board*/, i2c_master_bus_handle_t /*bus*/) noexcept {}
void SayPsram(const char* /*board*/) noexcept {}
void StartBoardClock(const char* /*board*/, i2c_master_bus_handle_t /*bus*/) noexcept {}

const DeviceConfig& SystemDevice() noexcept {
  if (idf::InT5()) {
    return kT5Config;
  }
  return idf::InPaperS3() ? kPaperS3Config : kUnknownConfig;
}

bool SetT5PanelOutputs(unsigned outputs) noexcept {
  if (refusalsAfterOe && (outputs & kT5OutputEnable) != 0) {
    refusals = *refusalsAfterOe;
    refusalsAfterOe.reset();
    t5Outputs = outputs;
    Note("OE high");
    return false;
  }
  if (refusals > 0) {
    --refusals;
    return false;
  }
  const unsigned changed = outputs ^ t5Outputs;
  t5Outputs = outputs;
  if ((changed & kT5OutputEnable) != 0) {
    oeFellOnTheBus = (outputs & kT5OutputEnable) == 0 && idf::FollowsBus(kT5PanelPins.data.front());
    Note(Level("OE", (outputs & kT5OutputEnable) != 0));
  }
  if ((changed & kT5Mode) != 0) {
    Note(Level("MODE", (outputs & kT5Mode) != 0));
  }
  if ((changed & (kT5Wakeup | kT5PowerUp | kT5VcomControl)) == 0) {
    return true;
  }
  chip->nowUs = idf::NowUs();
  return chip->SetLines(((outputs & kT5Wakeup) != 0 ? test::Tps65185Model::kWakeUp : 0U) |
                        ((outputs & kT5PowerUp) != 0 ? test::Tps65185Model::kPowerUp : 0U) |
                        ((outputs & kT5VcomControl) != 0 ? test::Tps65185Model::kVcomControl : 0U));
}

bool ReadT5Keys(std::uint8_t& port1) noexcept {
  constexpr unsigned kUserKey = 0x04U;
  t5KeyDown = !t5KeyDown;
  port1 = static_cast<std::uint8_t>(t5KeyDown ? 0xFFU & ~kUserKey : 0xFFU);
  return true;
}

bool SetMetalio4PlusPanelLines(unsigned lines) noexcept {
  metalioPort = lines;
  chip->nowUs = idf::NowUs();
  return chip->SetLines(((lines & kTpsWakeUp) != 0 ? test::Tps65185Model::kWakeUp : 0U) |
                        ((lines & kTpsPowerUp) != 0 ? test::Tps65185Model::kPowerUp : 0U) |
                        ((lines & kTpsVcomControl) != 0 ? test::Tps65185Model::kVcomControl : 0U));
}

bool ReadMetalio4PlusKeys(std::uint8_t& inputs) noexcept {
  inputs = std::exchange(keys, std::uint8_t{0xFF});
  return true;
}

}  // namespace bn::hw
