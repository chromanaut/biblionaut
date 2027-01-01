#include "hw/frame_clock.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace {

using bn::hw::ClockFrame;
using bn::hw::FrameRows;
using bn::hw::FrameTiming;
using bn::hw::PanelLines;

constexpr std::size_t kRowBytes = 6;
constexpr std::uint64_t kShiftUs = 3;  // The time that the model needs to shift a row.

// A row that the model drove, with its codes and its time.
struct Driven {
  int output = 0;  // The gate driver's output.
  std::vector<std::uint8_t> codes;
  std::uint64_t us = 0;
};

// A model of the two drivers that frame_clock.h describes. Its clock advances
// only when code waits on it. The model records each violation of the
// description in `faults`.
class DriverModel final : public PanelLines {
 public:
  explicit DriverModel(int outputs) : gate_(static_cast<std::size_t>(outputs), false) {}

  void SetStart(bool high) noexcept override { start_ = high; }

  void SetGateClock(bool high) noexcept override {
    if (high && !clock_) {
      // At the rising edge, the start signal enters the first output, and every
      // output's state moves to the next one.
      for (std::size_t output = gate_.size() - 1; output > 0; --output) {
        gate_[output] = gate_[output - 1];
      }
      gate_[0] = !start_;
      rose_ = now_;
      for (std::size_t output = 0; output < gate_.size(); ++output) {
        if (gate_[output]) {
          driving_.push_back(static_cast<int>(output));
        }
      }
    } else if (!high && clock_) {
      for (const int output : driving_) {
        driven.push_back({output, latched_, now_ - rose_});
      }
      driving_.clear();
    }
    clock_ = high;
  }

  void Latch() noexcept override {
    if (shifting_) {
      faults.push_back("latched while a row was shifting");
    }
    if (clock_) {
      faults.push_back("latched while a row was driven");
    }
    latched_ = shifted_;
  }

  void ShiftRow(std::span<const std::uint8_t> codes) noexcept override {
    if (shifting_) {
      faults.push_back("a row shifted before the last was in");
    }
    if (clock_) {
      shiftsAfterRise.push_back(now_ - rose_);
    }
    source_ = codes;
    copy_.assign(codes.begin(), codes.end());
    shifting_ = true;
    shiftEnds_ = now_ + kShiftUs;
  }

  bool WaitShifted() noexcept override {
    if (waits++ >= stopAfter) {
      return false;
    }
    if (!shifting_) {
      return true;
    }
    if (std::vector<std::uint8_t>(source_.begin(), source_.end()) != copy_) {
      faults.push_back("a row's codes changed while it was shifting");
    }
    now_ = std::max(now_, shiftEnds_);
    shifted_ = copy_;
    shifting_ = false;
    return true;
  }

  // Returns whether the gate clock is high.
  bool Driving() const { return clock_; }

  std::uint64_t NowUs() noexcept override { return now_; }
  void WaitUntil(std::uint64_t us) noexcept override { now_ = std::max(now_, us); }

  std::vector<Driven> driven;
  std::vector<std::string> faults;
  // For each row that began to shift while another row was driven, the time
  // since the other row's rising edge.
  std::vector<std::uint64_t> shiftsAfterRise;
  // The number of waits for a row after which every wait fails.
  std::size_t stopAfter = SIZE_MAX;
  std::size_t waits = 0;

 private:
  std::vector<bool> gate_;
  std::vector<int> driving_;
  bool start_ = true;
  bool clock_ = false;
  std::uint64_t now_ = 0;
  std::uint64_t rose_ = 0;
  std::span<const std::uint8_t> source_;
  std::vector<std::uint8_t> copy_;
  std::vector<std::uint8_t> shifted_ = std::vector<std::uint8_t>(kRowBytes, 0xEE);  // Arbitrary initial contents.
  std::vector<std::uint8_t> latched_ = std::vector<std::uint8_t>(kRowBytes, 0xEE);
  bool shifting_ = false;
  std::uint64_t shiftEnds_ = 0;
};

// Returns the codes of row `row`, whose number is in every byte.
std::vector<std::uint8_t> CodesOf(std::uint16_t row) {
  return std::vector<std::uint8_t>(kRowBytes, static_cast<std::uint8_t>(0x10 + row));
}

class NumberedRows final : public FrameRows {
 public:
  void Row(std::uint16_t row, std::span<std::uint8_t> codes) noexcept override {
    asked.push_back(row);
    const std::vector<std::uint8_t> made = CodesOf(row);
    std::ranges::copy(made, codes.begin());
  }
  std::vector<std::uint16_t> asked;
};

struct Frame {
  DriverModel model;
  NumberedRows rows;
  std::vector<std::uint8_t> first = std::vector<std::uint8_t>(kRowBytes, 0);
  std::vector<std::uint8_t> second = std::vector<std::uint8_t>(kRowBytes, 0);
  std::vector<std::uint8_t> idle = std::vector<std::uint8_t>(kRowBytes, 0);

  explicit Frame(int outputs) : model(outputs) {}

  std::uint32_t Clock(std::uint16_t rowCount, const FrameTiming& timing) {
    return ClockFrame(model, rows, rowCount, first, second, idle, timing);
  }
};

// Makes each row in `us` microseconds of the model's clock.
class SlowRows final : public FrameRows {
 public:
  SlowRows(DriverModel& model, std::uint64_t us) : model_(model), us_(us) {}
  void Row(std::uint16_t row, std::span<std::uint8_t> codes) noexcept override {
    model_.WaitUntil(model_.NowUs() + us_);
    const std::vector<std::uint8_t> made = CodesOf(row);
    std::ranges::copy(made, codes.begin());
  }

 private:
  DriverModel& model_;
  std::uint64_t us_;
};

TEST(FrameClock, SummarizesPreparationOverrunsAcrossFramesAndKeepsTheFirstPeak) {
  const FrameTiming timing{.rowUs = 10, .gapUs = 1};
  bn::hw::RowLateness summary;
  for (const auto extra : {0U, 1U, 2U, 3U, 10U, 11U, 11U}) {
    Frame frame(8);
    SlowRows slow(frame.model, timing.rowUs + extra);
    // The frame makes no codes while it drives its last two rows.
    EXPECT_EQ(ClockFrame(frame.model, slow, 5, frame.first, frame.second, frame.idle, timing, &summary),
              extra == 0 ? 0U : 3U);
    EXPECT_TRUE(frame.model.faults.empty());
    if (extra == 0) {
      EXPECT_EQ(summary.maxUs, 0U);
      EXPECT_EQ(summary.maxAtUs, 0U);
    }
  }
  EXPECT_EQ(summary.frames, 7U);
  EXPECT_EQ(summary.totalUs, 3U * (1 + 2 + 3 + 10 + 11 + 11));
  EXPECT_EQ(summary.over2Us, 12U);
  EXPECT_EQ(summary.over10Us, 6U);
  EXPECT_EQ(summary.maxUs, 11U);
  EXPECT_EQ(summary.maxFrame, 5U);
  EXPECT_EQ(summary.maxRow, 0U);
  EXPECT_GT(summary.maxAtUs, 0U);
}

TEST(FrameClock, DrivesEveryRowOnceWithItsOwnCodesForTheRowsTime) {
  Frame frame(8);
  const FrameTiming timing{.rowUs = 10, .gapUs = 1, .rowsBeforeFirst = 0};
  EXPECT_EQ(frame.Clock(5, timing), 0U);
  EXPECT_TRUE(frame.model.faults.empty()) << frame.model.faults.front();
  std::vector<Driven> rows;
  for (const Driven& driven : frame.model.driven) {
    if (driven.codes != frame.idle) {
      rows.push_back(driven);
    }
  }
  ASSERT_EQ(rows.size(), 5U);
  for (std::uint16_t row = 0; row < 5; ++row) {
    EXPECT_EQ(rows[row].output, row);
    EXPECT_EQ(rows[row].codes, CodesOf(row));
    EXPECT_EQ(rows[row].us, timing.rowUs);
  }
  EXPECT_EQ(frame.rows.asked, (std::vector<std::uint16_t>{0, 1, 2, 3, 4}));
}

TEST(FrameClock, DrivesNothingAtTheOutputsBeforeTheFirstRow) {
  Frame frame(10);
  EXPECT_EQ(frame.Clock(4, {.rowUs = 20, .gapUs = 2, .rowsBeforeFirst = 3}), 0U);
  EXPECT_TRUE(frame.model.faults.empty()) << frame.model.faults.front();
  for (const Driven& driven : frame.model.driven) {
    if (driven.output < 3) {
      EXPECT_EQ(driven.codes, frame.idle) << "output " << driven.output;
    } else if (driven.output < 7) {
      EXPECT_EQ(driven.codes, CodesOf(static_cast<std::uint16_t>(driven.output - 3))) << "output " << driven.output;
      EXPECT_EQ(driven.us, 20U);
    } else {
      EXPECT_EQ(driven.codes, frame.idle) << "output " << driven.output;
    }
  }
}

TEST(FrameClock, DrivesNothingPastTheLastRow) {
  Frame frame(8);
  EXPECT_EQ(frame.Clock(3, {.rowUs = 10, .gapUs = 1, .rowsBeforeFirst = 0}), 0U);
  ASSERT_FALSE(frame.model.driven.empty());
  const Driven& last = frame.model.driven.back();
  EXPECT_EQ(last.output, 3);
  EXPECT_EQ(last.codes, frame.idle);
}

TEST(FrameClock, NeverLatchesWhileARowIsShiftingOrDrivenOrChangesARowWhileItShifts) {
  for (std::uint16_t before = 0; before < 3; ++before) {
    for (std::uint16_t rows = 0; rows < 6; ++rows) {
      Frame frame(12);
      EXPECT_EQ(frame.Clock(rows, {.rowUs = 4, .gapUs = 1, .rowsBeforeFirst = before}), 0U);
      EXPECT_TRUE(frame.model.faults.empty()) << rows << " rows: " << frame.model.faults.front();
    }
  }
}

TEST(FrameClock, CountsRowsDrivenTooLongBecauseTheRowTwoAfterItWasSlowToMake) {
  // ClockFrame makes a row while it drives the row two before it. A row takes
  // 15 us to make and 10 us to drive, so every row except the last two is
  // driven too long.
  Frame frame(8);
  SlowRows slow(frame.model, 15);
  const FrameTiming timing{.rowUs = 10, .gapUs = 1, .rowsBeforeFirst = 0};
  EXPECT_EQ(ClockFrame(frame.model, slow, 5, frame.first, frame.second, frame.idle, timing), 3U);
  ASSERT_GE(frame.model.driven.size(), 5U);
  EXPECT_EQ(frame.model.driven[0].us, 15U);
  EXPECT_EQ(frame.model.driven[2].us, 15U);
  EXPECT_EQ(frame.model.driven[3].us, 10U);
  EXPECT_EQ(frame.model.driven[4].us, 10U);
  // With rows made in time, no row is driven too long.
  Frame quick(8);
  SlowRows enough(quick.model, 9);
  EXPECT_EQ(ClockFrame(quick.model, enough, 5, quick.first, quick.second, quick.idle, timing), 0U);
}

TEST(FrameClock, EndsAtOnceWithNoRowDrivenWhereverTheLinesStop) {
  constexpr std::uint16_t kRows = 5;
  const FrameTiming timing{.rowUs = 10, .gapUs = 1, .rowsBeforeFirst = 2};
  // A frame waits once for each row, and also for the codes that drive nothing,
  // before the first row and after the last.
  constexpr std::size_t kWaits = kRows + 2;
  for (std::size_t stop = 0; stop < kWaits; ++stop) {
    Frame frame(10);
    frame.model.stopAfter = stop;
    (void)frame.Clock(kRows, timing);
    EXPECT_EQ(frame.model.waits, stop + 1) << stop;
    EXPECT_FALSE(frame.model.Driving()) << stop;
    EXPECT_TRUE(frame.model.faults.empty()) << stop;
    // The frame drove every row whose codes had arrived before the stop, for
    // the row's whole time.
    const std::size_t rowsIn = stop == 0 ? 0 : stop - 1;
    std::size_t driven = 0;
    for (const Driven& row : frame.model.driven) {
      driven += row.output >= timing.rowsBeforeFirst ? 1U : 0U;
    }
    EXPECT_EQ(driven, rowsIn) << stop;
  }
  Frame whole(10);
  (void)whole.Clock(kRows, timing);
  EXPECT_EQ(whole.model.waits, kWaits);
}

TEST(FrameClock, BeginsSendingTheNextRowAsSoonAsARowIsDrivenHoweverLongRowsTakeToMake) {
  // Making a row takes most of a row's time. ClockFrame still begins to send
  // each row at the rising edge of the previous row, so the port's signal that
  // the row has shifted in comes at the same point of every row.
  Frame frame(8);
  SlowRows slow(frame.model, 7);
  const FrameTiming timing{.rowUs = 10, .gapUs = 1, .rowsBeforeFirst = 2};
  EXPECT_EQ(ClockFrame(frame.model, slow, 6, frame.first, frame.second, frame.idle, timing), 0U);
  EXPECT_TRUE(frame.model.faults.empty()) << frame.model.faults.front();
  ASSERT_EQ(frame.model.shiftsAfterRise.size(), 6U);
  for (const std::uint64_t after : frame.model.shiftsAfterRise) {
    EXPECT_EQ(after, 0U);
  }
}

TEST(FrameClock, ClocksAFrameInItsRowsTimesAndGapsPlusAFewShifts) {
  Frame frame(600);
  const FrameTiming timing{.rowUs = 10, .gapUs = 1, .rowsBeforeFirst = 0};
  EXPECT_EQ(frame.Clock(540, timing), 0U);
  // Each row takes its time and its gap. Before that, the frame shifts codes
  // that drive nothing, and then the first row.
  const std::uint64_t ends = frame.model.NowUs();
  const std::uint64_t rows = std::uint64_t{540} * (timing.rowUs + timing.gapUs);
  EXPECT_GE(ends, rows);
  EXPECT_LE(ends, rows + (4 * kShiftUs) + (std::uint64_t{2} * timing.gapUs));
}

}  // namespace
