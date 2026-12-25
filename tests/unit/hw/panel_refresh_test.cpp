#include <driver/gpio.h>
#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

#include "core/display.h"
#include "hw/drive_codes.h"
#include "hw/trace_ids.h"
#include "idf_model.h"
#include "s3panel/panel_bus.h"
#include "s3panel/panel_controller.h"
#include "s3panel/panel_supply.h"
#include "trace_fakes.h"

// The refresh task of the panels with no controller, compiled as the firmware
// compiles it (idf_model.h), over a supply whose power can fail to go down
// and a bus that can lose rows.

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
                              .frames = {.toBlack = 4, .darkGray = 2, .lightGray = 4},
                              .order = PixelOrder::kFirstHighest};

class FakeSupply final : public PanelSupply {
 public:
  [[nodiscard]] bool Up() noexcept override {
    ++ups;
    high = true;
    return comesUp;
  }
  [[nodiscard]] bool Drive() noexcept override { return true; }
  void StopDriving() noexcept override {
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
    return true;
  }

  bool comesUp = true;
  unsigned stuck = 0;  // How many more calls of Down() fail.
  unsigned ups = 0;
  unsigned downs = 0;
  bool high = false;
  // When the panel's drivers were last switched off, and whether a row was
  // driven then; and when the power last went down, and whether the
  // processor still drove the panel's lines.
  std::uint64_t stoppedAtUs = 0;
  bool rowDriven = false;
  std::uint64_t downAtUs = 0;
  bool linesDriven = false;
};

// The controller and its supply outlive the test, as the refresh task does.
class PanelRefresh : public ::testing::Test {
 protected:
  void SetUp() override {
    idf::Hw() = {};
    idf::Hw().rowSent = [this](std::size_t /*bytes*/) {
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
  void TearDown() override { idf::Hw() = {}; }

 public:
  // One refresh, until the controller hands it back.
  void Refresh(core::RefreshMode mode = core::RefreshMode::kFast) {
    rowsSent = 0;
    ASSERT_TRUE(panel.StartRefresh(mode));
    const std::uint64_t asked = idf::NowUs();
    while (panel.Busy()) {
      ASSERT_LT(idf::NowUs() - asked, 30'000'000U) << "the refresh does not end";
      idf::WaitUs(1'000);
    }
  }

  // A refresh whose row `row` takes `us`, or one of the values for a row that
  // the bus loses (idf_model.h).
  void RefreshWithOddRow(std::size_t row, int us) {
    oddRow = row;
    oddRowTakes = us;
    Refresh();
    oddRow = kNone;
  }

  static constexpr std::size_t kNone = SIZE_MAX;
  std::size_t rowsSent = 0;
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

TEST_F(PanelRefresh, TriesEverySecondToTakeDownPowerThatStaysUp) {
  const int heldBefore = idf::AwakeHolds();
  ASSERT_TRUE(panel.Start());
  supply.stuck = 3;
  Refresh();
  // The page is on the panel, whatever the power does.
  EXPECT_TRUE(panel.LastSent());
  idf::WaitUs(500'000);
  EXPECT_EQ(supply.downs, 1U);
  EXPECT_TRUE(supply.high);
  // The chip stays awake to try again, with nobody asking the panel anything.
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
  // The task goes on trying for as long as the processor runs.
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
  // The bus falls behind partway through the refresh, and stays behind.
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

// The longest that a bus which has stopped may keep the panel driven: nine
// waits of a millisecond, with a row driven for its 50 us and the 2 us after
// it between two of them, and before the first.
constexpr std::uint64_t kMostDrivenUs = 9 * (1'000 + 52) + 50;
// Then the bus has 2 ms for the rows it still holds.
constexpr std::uint64_t kMostUntilDownUs = kMostDrivenUs + 2'000 + 100;

TEST_F(PanelRefresh, TakesThePowerDownSoonAfterTheBusStops) {
  ASSERT_TRUE(panel.Start());
  Refresh();
  (void)test::ArgsOf(trace, kInstantPanelRowsLost);
  const std::size_t whole = rowsSent;
  // Wherever it stops: at the first row, in the middle and at the last row but
  // one, on the driver's first and second row and later ones.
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
    // The lines are let go before the panel loses its supply.
    EXPECT_EQ(supply.downs, downs + 1) << row;
    EXPECT_LE(supply.downAtUs - oddRowAtUs, kMostUntilDownUs) << row;
    EXPECT_FALSE(supply.linesDriven) << row;
    EXPECT_FALSE(supply.high) << row;
    EXPECT_LE(rowsSent, row + 2) << row;
    EXPECT_EQ(test::ArgsOf(trace, kInstantPanelRowsLost), std::vector<std::uint32_t>{9}) << row;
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
  // One row late, one that holds the next one up as well, and one that takes
  // the eight waits that a refresh may have.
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

TEST(S3PanelBus, RefusesARowThatItsDriverWouldWaitToTake) {
  idf::Hw() = {};
  idf::Hw().rowSent = [](std::size_t /*bytes*/) { return idf::kRowNeverOut; };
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
  EXPECT_FALSE(bus.Reclaim());
  EXPECT_FALSE(bus.Start(kShape.clockHz, S3PanelBus::InterruptCore::kThis));
  EXPECT_FALSE(idf::IsOutput(kPins.sourceClock));
  idf::Hw() = {};
}

}  // namespace
}  // namespace bn::hw
