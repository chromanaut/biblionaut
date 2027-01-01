#include <driver/gpio.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>
#include <vector>

#include "core/display.h"
#include "hw/drive_codes.h"
#include "hw/trace_ids.h"
#include "idf_model.h"
#include "s3panel/drive_panel.h"
#include "s3panel/panel_bus.h"
#include "s3panel/panel_controller.h"
#include "s3panel/panel_supply.h"
#include "trace_fakes.h"

// Tests the refresh task of the panels without a controller, over a supply that
// can fail to switch off and a bus that can lose rows. idf_model.h replaces
// ESP-IDF. Other tests here run only the sequence that the task shares with the
// other code that drives these panels (s3panel/drive_panel.h).

namespace bn::hw {
namespace {

namespace idf = test::idf;

constexpr S3PanelPins kPins{
    .data = {GPIO_NUM_5, GPIO_NUM_6, GPIO_NUM_7, GPIO_NUM_8, GPIO_NUM_9, GPIO_NUM_10, GPIO_NUM_11, GPIO_NUM_12},
    .sourceClock = GPIO_NUM_13,
    .sourceStart = GPIO_NUM_14,
    .dataOrCommand = GPIO_NUM_15,
    .latch = GPIO_NUM_16,
    .gateClock = GPIO_NUM_17,
    .gateStart = GPIO_NUM_18,
};
constexpr S3PanelShape kShape{.width = 32,
                              .rows = 12,
                              .rowPadding = 4,
                              .clockHz = 16'000'000,
                              .timing = {.rowUs = 50, .gapUs = 2, .rowsBeforeFirst = 4},
                              .frames = {.toBlack = 4, .darkGray = 1, .lightGray = 2, .toWhite = 8},
                              .order = PixelOrder::kFirstHighest};

class FakeSupply final : public PanelSupply {
 public:
  [[nodiscard]] bool Up() noexcept override {
    ++ups;
    high = true;
    return comesUp;
  }
  [[nodiscard]] bool Drive() noexcept override {
    on = true;
    NoteFloatingLines();
    return drives;
  }
  void StopDriving() noexcept override {
    NoteFloatingLines();
    on = staysOn;
    ++stops;
    stoppedAtUs = idf::NowUs();
    rowDriven = idf::Driven(kPins.gateClock);
  }
  [[nodiscard]] bool Down() noexcept override {
    ++downs;
    downAtUs = idf::NowUs();
    linesDriven = idf::IsOutput(kPins.sourceClock) || idf::IsOutput(kPins.gateStart) || idf::IsOutput(kPins.data[0]);
    if (stuck > 0) {
      --stuck;
      return false;
    }
    high = false;
    on = false;
    return true;
  }
  [[nodiscard]] bool DriversOff() const noexcept override { return !on; }

  void NoteFloatingLines() noexcept { floated = floated || (on && !idf::IsOutput(kPins.gateClock)); }

  bool comesUp = true;
  bool drives = true;
  unsigned stuck = 0;    // How many more calls of Down() fail.
  bool staysOn = false;  // StopDriving() cannot switch the drivers off.
  unsigned ups = 0;
  unsigned stops = 0;
  unsigned downs = 0;
  bool high = false;
  // Whether the panel's drivers are on, and whether they were ever on while the
  // processor did not drive their inputs.
  bool on = false;
  bool floated = false;
  // When the panel's drivers were last switched off, and whether a row was
  // driven then. When the power last went down, and whether the processor still
  // drove the panel's lines then.
  std::uint64_t stoppedAtUs = 0;
  bool rowDriven = false;
  std::uint64_t downAtUs = 0;
  bool linesDriven = false;
};

// The controller and its supply are never freed, because the refresh task
// continues after the test.
class PanelRefresh : public ::testing::Test {
 protected:
  void SetUp() override {
    idf::Hw() = {};
    idf::Hw().rowSent = [this](std::span<const std::uint8_t> codes) {
      drovePixels = drovePixels || std::ranges::any_of(codes, [](std::uint8_t four) { return four != 0; });
      const std::size_t row = rowsSent++;
      if (row == oddRow) {
        oddRowAtUs = idf::NowUs();
        return oddRowTakes;
      }
      if (row >= refusedFrom) {
        return idf::kRowRefused;
      }
      return row >= lateFrom && row < lateFrom + lateRows ? 1'500 : 15;
    };
  }
  void TearDown() override {
    idf::EndRows();
    EXPECT_TRUE(S3PanelBus::Reclaim());
    idf::Hw() = {};
  }

 public:
  // Runs one refresh, and waits until the controller has finished it.
  void Refresh(core::RefreshMode mode = core::RefreshMode::kFast) {
    rowsSent = 0;
    drovePixels = false;
    ASSERT_TRUE(panel.StartRefresh(mode));
    const std::uint64_t asked = idf::NowUs();
    while (panel.Busy()) {
      ASSERT_LT(idf::NowUs() - asked, 30'000'000U) << "the refresh does not end";
      idf::WaitUs(1'000);
    }
  }

  // Runs a refresh in which row `row` takes `us` microseconds. `us` can also be
  // one of the values for a row that the bus loses (idf_model.h).
  void RefreshWithOddRow(std::size_t row, int us) {
    oddRow = row;
    oddRowTakes = us;
    Refresh();
    oddRow = kNone;
  }

  static constexpr std::size_t kNone = SIZE_MAX;
  std::size_t rowsSent = 0;
  bool drovePixels = false;  // Whether any row had a code that moves a pixel.
  std::size_t lateFrom = kNone / 2;
  std::size_t lateRows = 0;
  std::size_t refusedFrom = kNone;
  std::size_t oddRow = kNone;
  int oddRowTakes = 0;
  std::uint64_t oddRowAtUs = 0;

  FakeSupply& supply = *new FakeSupply;
  S3PanelController& panel = *new S3PanelController(
      supply, kPins, kShape,
      {.found = []() noexcept { return true; }, .turn = core::PanelTurn::kNone, .taskName = "refresh"});
  test::TraceFixture<4096> trace;
};

TEST_F(PanelRefresh, TakesThePowerDownAfterEachRefreshAndLetsTheChipSleep) {
  const int heldBefore = idf::AwakeHolds();
  ASSERT_TRUE(panel.Start());
  Refresh();
  EXPECT_TRUE(panel.LastSent());
  EXPECT_TRUE(panel.LastExact());
  EXPECT_GT(rowsSent, kShape.rows);
  EXPECT_TRUE(panel.Sleep());
  EXPECT_EQ(supply.ups, 1U);
  EXPECT_EQ(supply.downs, 1U);
  EXPECT_FALSE(supply.high);
  EXPECT_EQ(idf::AwakeHolds(), heldBefore);
  EXPECT_TRUE(test::ArgsOf(trace, kInstantPanelPowerStuck).empty());
}

TEST_F(PanelRefresh, DrivesWhatAFailedRefreshLeftOut) {
  ASSERT_TRUE(panel.Start());
  Refresh();
  EXPECT_FALSE(drovePixels) << "nothing had changed";
  std::ranges::fill(panel.NextImage(), std::uint8_t{0});
  supply.comesUp = false;
  Refresh();
  EXPECT_FALSE(panel.LastSent());
  // The controller still assumes that the panel shows the previous image.
  supply.comesUp = true;
  Refresh();
  EXPECT_TRUE(panel.LastSent());
  EXPECT_TRUE(drovePixels);
  Refresh();
  EXPECT_FALSE(drovePixels) << "the panel shows the new image";
}

TEST_F(PanelRefresh, TriesEverySecondToTakeDownPowerThatStaysUp) {
  const int heldBefore = idf::AwakeHolds();
  ASSERT_TRUE(panel.Start());
  supply.stuck = 3;
  Refresh();
  // The panel shows the page even though the power stays up.
  EXPECT_TRUE(panel.LastSent());
  idf::WaitUs(500'000);
  EXPECT_EQ(supply.downs, 1U);
  EXPECT_TRUE(supply.high);
  // The chip stays awake to try again, although the test calls no function of
  // the panel.
  EXPECT_EQ(idf::AwakeHolds(), heldBefore + 1);
  idf::WaitUs(3'000'000);
  EXPECT_FALSE(supply.high);
  EXPECT_EQ(supply.downs, 4U);
  EXPECT_EQ(idf::AwakeHolds(), heldBefore);
  EXPECT_EQ(test::ArgsOf(trace, kInstantPanelPowerStuck), (std::vector<std::uint32_t>{1, 2, 3}));
  idf::WaitUs(5'000'000);
  EXPECT_EQ(supply.downs, 4U);
}

TEST_F(PanelRefresh, StartsNoRefreshWhileThePowerOfTheLastOneStaysUp) {
  ASSERT_TRUE(panel.Start());
  supply.stuck = 2;
  Refresh();
  Refresh();
  EXPECT_FALSE(panel.LastSent());
  EXPECT_EQ(supply.ups, 1U);
  EXPECT_EQ(rowsSent, 0U);
  Refresh();
  EXPECT_TRUE(panel.LastSent());
  EXPECT_EQ(supply.ups, 2U);
}

TEST_F(PanelRefresh, ReportsPowerThatStaysUpAsThePanelGoesToSleep) {
  ASSERT_TRUE(panel.Start());
  supply.stuck = 3;
  Refresh();
  EXPECT_TRUE(panel.Sleep()) << "a later try took it down";
  EXPECT_FALSE(supply.high);

  ASSERT_TRUE(panel.Start());
  supply.stuck = 1000;
  Refresh();
  const std::uint64_t asked = idf::NowUs();
  EXPECT_FALSE(panel.Sleep());
  EXPECT_LT(idf::NowUs() - asked, 1'000'000U);
  EXPECT_TRUE(supply.high);
  // The task tries again for as long as the processor runs.
  supply.stuck = 0;
  idf::WaitUs(1'100'000);
  EXPECT_FALSE(supply.high);
}

TEST_F(PanelRefresh, TakesThePowerDownAfterAStartThatFailedPartway) {
  ASSERT_TRUE(panel.Start());
  supply.comesUp = false;
  supply.stuck = 1;
  Refresh();
  EXPECT_FALSE(panel.LastSent());
  EXPECT_EQ(rowsSent, 0U);
  EXPECT_TRUE(supply.high);
  idf::WaitUs(1'100'000);
  EXPECT_FALSE(supply.high);
}

TEST_F(PanelRefresh, KeepsARefreshWithALateRowButDoesNotCallItExact) {
  ASSERT_TRUE(panel.Start());
  lateFrom = 20;
  lateRows = 1;
  Refresh();
  EXPECT_TRUE(panel.LastSent());
  EXPECT_FALSE(panel.LastExact());
  EXPECT_EQ(test::ArgsOf(trace, kInstantPanelRowsLost), (std::vector<std::uint32_t>{1}));

  lateRows = 0;
  Refresh();
  EXPECT_TRUE(panel.LastExact());
  EXPECT_TRUE(test::ArgsOf(trace, kInstantPanelRowsLost).empty());
}

TEST_F(PanelRefresh, ReportsARefreshWhoseRowsDidNotReachThePanelAsNotSent) {
  ASSERT_TRUE(panel.Start());
  // The bus is late from the middle of the refresh to its end.
  lateFrom = 40;
  lateRows = kNone / 2;
  Refresh();
  EXPECT_FALSE(panel.LastSent());
  EXPECT_FALSE(panel.LastExact());

  lateRows = 0;
  refusedFrom = 60;
  Refresh();
  EXPECT_FALSE(panel.LastSent());
  EXPECT_FALSE(panel.LastExact());

  refusedFrom = kNone;
  Refresh();
  EXPECT_TRUE(panel.LastSent());
  EXPECT_TRUE(panel.Sleep());
}

// The longest time for which a stopped bus may keep the panel driven: nine
// waits of a millisecond, each after a row of 50 us and its gap of 2 us.
constexpr std::uint64_t kMostDrivenUs = 9 * (1'000 + 52) + 50;
// The bus then has 2 ms for the rows that it still holds.
constexpr std::uint64_t kMostUntilDownUs = kMostDrivenUs + 2'000 + 100;

TEST_F(PanelRefresh, TakesThePowerDownSoonAfterTheBusStops) {
  ASSERT_TRUE(panel.Start());
  Refresh();
  (void)test::ArgsOf(trace, kInstantPanelRowsLost);
  const std::size_t whole = rowsSent;
  // The bus stops at each of these rows: the first three, one in the middle,
  // and one near the end.
  for (const std::size_t row : {std::size_t{0}, std::size_t{1}, std::size_t{2}, whole / 2, whole - 10}) {
    S3PanelController& stopped = *new S3PanelController(
        supply, kPins, kShape,
        {.found = []() noexcept { return true; }, .turn = core::PanelTurn::kNone, .taskName = "refresh"});
    ASSERT_TRUE(stopped.Start());
    rowsSent = 0;
    oddRow = row;
    oddRowTakes = idf::kRowNeverOut;
    const unsigned downs = supply.downs;
    ASSERT_TRUE(stopped.StartRefresh(core::RefreshMode::kFast));
    idf::WaitUs(1'000'000);
    ASSERT_FALSE(stopped.Busy()) << row;
    EXPECT_FALSE(stopped.LastSent()) << row;
    EXPECT_FALSE(stopped.LastExact()) << row;
    EXPECT_LE(supply.stoppedAtUs - oddRowAtUs, kMostDrivenUs) << row;
    EXPECT_FALSE(supply.rowDriven) << row;
    // The processor releases the lines before the panel loses its supply.
    EXPECT_EQ(supply.downs, downs + 1) << row;
    EXPECT_LE(supply.downAtUs - oddRowAtUs, kMostUntilDownUs) << row;
    EXPECT_FALSE(supply.linesDriven) << row;
    EXPECT_FALSE(supply.high) << row;
    EXPECT_LE(rowsSent, row + 2) << row;
    EXPECT_EQ(test::ArgsOf(trace, kInstantPanelRowsLost), std::vector<std::uint32_t>{9}) << row;
    // Frees the LCD unit for the next controller.
    idf::EndRows();
  }
}

TEST_F(PanelRefresh, TakesThePowerDownSoonAfterTheBusLosesOneReport) {
  ASSERT_TRUE(panel.Start());
  RefreshWithOddRow(40, idf::kRowNotReported);
  EXPECT_FALSE(panel.LastSent());
  EXPECT_LE(supply.stoppedAtUs - oddRowAtUs, kMostDrivenUs);
  EXPECT_FALSE(supply.rowDriven);
  idf::WaitUs(10'000);
  EXPECT_LE(supply.downAtUs - oddRowAtUs, kMostUntilDownUs);
  EXPECT_FALSE(supply.high);
  EXPECT_LE(rowsSent, 40U + 10U);
  EXPECT_EQ(test::ArgsOf(trace, kInstantPanelRowsLost), std::vector<std::uint32_t>{9});
}

TEST_F(PanelRefresh, BringsNoPowerUpForABusThatHoldsARowAndUsesTheBusAgainOnceTheRowIsOut) {
  ASSERT_TRUE(panel.Start());
  RefreshWithOddRow(40, 3'000'000);
  EXPECT_FALSE(panel.LastSent());
  EXPECT_EQ(supply.ups, 1U);
  Refresh();
  EXPECT_FALSE(panel.LastSent());
  EXPECT_FALSE(panel.LastExact());
  EXPECT_EQ(supply.ups, 1U);
  EXPECT_EQ(rowsSent, 0U);
  EXPECT_FALSE(test::ArgsOf(trace, kInstantPanelRowsLost).empty());

  idf::WaitUs(4'000'000);
  Refresh();
  EXPECT_TRUE(panel.LastSent());
  EXPECT_TRUE(panel.LastExact());
  EXPECT_EQ(supply.ups, 2U);
  EXPECT_TRUE(panel.Sleep());
}

TEST_F(PanelRefresh, SendsTheRestOfARefreshThatOneRowHeldUp) {
  ASSERT_TRUE(panel.Start());
  Refresh();
  const std::size_t whole = rowsSent;
  // A row that is late by itself, a row that also delays the next one, and a
  // row that needs the eight waits that a refresh may have.
  for (const auto& [us, waits] : {std::pair{1'500, 1U}, std::pair{2'500, 2U}, std::pair{8'500, 8U}}) {
    (void)test::ArgsOf(trace, kInstantPanelRowsLost);
    RefreshWithOddRow(40, us);
    EXPECT_TRUE(panel.LastSent()) << us;
    EXPECT_FALSE(panel.LastExact()) << us;
    EXPECT_EQ(rowsSent, whole) << us;
    EXPECT_EQ(test::ArgsOf(trace, kInstantPanelRowsLost), std::vector<std::uint32_t>{waits}) << us;
  }
  RefreshWithOddRow(40, 9'500);
  EXPECT_FALSE(panel.LastSent());
  EXPECT_LT(rowsSent, whole);
}

// Tests only the sequence, with a separate bus.
class DrivesPanel : public ::testing::Test {
 protected:
  void TearDown() override {
    idf::EndRows();
    EXPECT_TRUE(S3PanelBus::Reclaim());
    idf::Hw() = {};
  }

 public:
  PanelDrive Drive(S3PanelBus& bus, bool framesSent = true) {
    return DrivePanel(
        supply, bus, kShape.clockHz, S3PanelBus::InterruptCore::kThis, [this] { return supply.Up(); },
        [this, &bus, framesSent] {
          ++frames;
          bus.ShiftRow(row);
          return framesSent;
        });
  }

  // Static, because a bus may keep a row that never finishes
  // (S3PanelBus::Reclaim()).
  static S3PanelBus& First() {
    static S3PanelBus bus(kPins, kShape);
    return bus;
  }
  static S3PanelBus& Second() {
    static S3PanelBus bus(kPins, kShape);
    return bus;
  }

  FakeSupply supply;
  unsigned frames = 0;
  const std::vector<std::uint8_t> row = std::vector<std::uint8_t>(kShape.SentBytes());
};

TEST_F(DrivesPanel, LetsThePanelGoWhicheverStepFails) {
  EXPECT_EQ(Drive(First()), PanelDrive::kSent);
  EXPECT_EQ(supply.stops, 1U);
  EXPECT_FALSE(idf::IsOutput(kPins.sourceClock));
  // The caller must switch the voltages off.
  EXPECT_EQ(supply.downs, 0U);

  EXPECT_EQ(Drive(First(), false), PanelDrive::kFailed);
  EXPECT_EQ(supply.stops, 2U);
  EXPECT_FALSE(idf::IsOutput(kPins.sourceClock));

  supply.drives = false;
  EXPECT_EQ(Drive(First()), PanelDrive::kFailed);
  EXPECT_EQ(supply.stops, 3U);
  EXPECT_FALSE(idf::IsOutput(kPins.sourceClock));
  EXPECT_EQ(frames, 2U);

  supply.comesUp = false;
  EXPECT_EQ(Drive(First()), PanelDrive::kNotUp);
  EXPECT_EQ(supply.stops, 3U);
  EXPECT_EQ(frames, 2U);
  EXPECT_FALSE(supply.floated);
}

TEST_F(DrivesPanel, BringsNoVoltageUpWhileAnotherBusHoldsARow) {
  idf::Hw().rowSent = [](std::span<const std::uint8_t> /*row*/) { return 5'000'000; };
  EXPECT_EQ(Drive(First()), PanelDrive::kSent);
  EXPECT_EQ(supply.ups, 1U);
  for (S3PanelBus* bus : {&First(), &Second()}) {
    EXPECT_EQ(Drive(*bus), PanelDrive::kBusHeld);
    EXPECT_FALSE(bus->Start(kShape.clockHz, S3PanelBus::InterruptCore::kThis));
  }
  EXPECT_EQ(supply.ups, 1U);
  EXPECT_EQ(supply.stops, 1U);
  EXPECT_EQ(frames, 1U);

  // Once the row has finished, both buses can use the LCD unit again.
  idf::Hw() = {};
  idf::WaitUs(6'000'000);
  EXPECT_EQ(Drive(Second()), PanelDrive::kSent);
  EXPECT_EQ(Drive(First()), PanelDrive::kSent);
  EXPECT_EQ(supply.ups, 3U);
}

TEST_F(DrivesPanel, TakesTheVoltagesDownHoweverOftenThatFails) {
  EXPECT_EQ(Drive(First()), PanelDrive::kSent);
  supply.stuck = 3;
  unsigned warnings = 0;
  const std::uint64_t began = idf::NowUs();
  TakePanelDown(supply, First(), [&warnings] { ++warnings; });
  EXPECT_FALSE(supply.high);
  EXPECT_EQ(warnings, 3U);
  EXPECT_EQ(supply.downs, 4U);
  EXPECT_LE(idf::NowUs() - began, 1'500'000U);

  TakePanelDown(supply, First(), [&warnings] { ++warnings; });
  EXPECT_EQ(warnings, 3U);
}

TEST_F(DrivesPanel, HoldsTheLinesLowWhileTheDriversMayBeOn) {
  constexpr std::array kLines{kPins.data[0],       kPins.data[1], kPins.data[2],   kPins.data[3],     kPins.data[4],
                              kPins.data[5],       kPins.data[6], kPins.data[7],   kPins.sourceClock, kPins.sourceStart,
                              kPins.dataOrCommand, kPins.latch,   kPins.gateClock, kPins.gateStart};
  const auto held = [](gpio_num_t pin) { return idf::IsOutput(pin) && !idf::Driven(pin) && !idf::FollowsBus(pin); };
  // In the second case, the bus keeps a row that takes 5 s.
  for (const int rowUs : {15, 5'000'000}) {
    SCOPED_TRACE(rowUs);
    idf::Hw().rowSent = [rowUs](std::span<const std::uint8_t> /*row*/) { return rowUs; };
    supply.staysOn = true;
    supply.stuck = 2;
    EXPECT_EQ(Drive(First()), PanelDrive::kSent);
    EXPECT_TRUE(std::ranges::all_of(kLines, held));
    for (unsigned tried = 0; tried < 2; ++tried) {
      EXPECT_FALSE(PanelDown(supply, First()));
      EXPECT_TRUE(std::ranges::all_of(kLines, held));
    }
    EXPECT_FALSE(supply.floated);
    EXPECT_TRUE(PanelDown(supply, First()));
    EXPECT_TRUE(std::ranges::none_of(kLines, idf::IsOutput));

    // The next refresh drives the panel as usual.
    idf::Hw() = {};
    idf::WaitUs(6'000'000);
    supply.staysOn = false;
    EXPECT_EQ(Drive(First()), PanelDrive::kSent);
    EXPECT_FALSE(idf::IsOutput(kPins.sourceClock));
    EXPECT_TRUE(PanelDown(supply, First()));
  }
}

TEST(S3PanelBus, RefusesARowThatItsDriverWouldWaitToTake) {
  idf::Hw() = {};
  idf::Hw().rowSent = [](std::span<const std::uint8_t> /*row*/) { return idf::kRowNeverOut; };
  // Static, because it keeps a bus that never finishes (S3PanelBus::Reclaim()).
  static S3PanelBus bus(kPins, kShape);
  ASSERT_TRUE(bus.Start(kShape.clockHz, S3PanelBus::InterruptCore::kThis));
  const std::vector<std::uint8_t> row(kShape.SentBytes());
  bus.ShiftRow(row);
  bus.ShiftRow(row);
  EXPECT_FALSE(bus.Failed());
  bus.ShiftRow(row);
  EXPECT_TRUE(bus.Failed());
  EXPECT_EQ(bus.RefusedShifts(), 1U);
  EXPECT_FALSE(bus.WaitShifted());
  bus.Stop();
  EXPECT_FALSE(S3PanelBus::Reclaim());
  EXPECT_FALSE(bus.Start(kShape.clockHz, S3PanelBus::InterruptCore::kThis));
  EXPECT_FALSE(idf::IsOutput(kPins.sourceClock));
  idf::EndRows();
  EXPECT_TRUE(S3PanelBus::Reclaim());
  idf::Hw() = {};
}

}  // namespace
}  // namespace bn::hw
