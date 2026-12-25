#include "hw/frame_clock.h"

namespace bn::hw {

namespace {

// Pulses the gate clock, so that the latched codes are driven for `highUs`,
// with the start line low at the rising edge if `start` is true.
void GatePulse(PanelLines& lines, bool start, std::uint32_t highUs, std::uint32_t gapUs) noexcept {
  if (start) {
    lines.SetStart(false);
  }
  lines.SetGateClock(true);
  const std::uint64_t rose = lines.NowUs();
  if (start) {
    lines.SetStart(true);
  }
  lines.WaitUntil(rose + highUs);
  lines.SetGateClock(false);
  lines.WaitUntil(lines.NowUs() + gapUs);
}

}  // namespace

std::uint32_t ClockFrame(PanelLines& lines, FrameRows& source, std::uint16_t rows, std::span<std::uint8_t> first,
                         std::span<std::uint8_t> second, std::span<const std::uint8_t> idle, const FrameTiming& timing,
                         RowLateness* summary) noexcept {
  // The codes for row `row` are made in `first` if the row is even and in
  // `second` if it is odd: one row's codes are sent from one buffer while
  // the next row's codes wait in the other.
  const auto codesOf = [first, second](std::uint32_t row) { return row % 2 == 0 ? first : second; };

  // Drive nothing until the first row: latch codes that drive nothing, shift
  // the first row's codes in behind them, and make the second row's.
  lines.ShiftRow(idle);
  if (!lines.WaitShifted()) {
    return 0;
  }
  lines.Latch();
  if (rows > 0) {
    source.Row(0, codesOf(0));
    lines.ShiftRow(codesOf(0));
  }
  if (rows > 1) {
    source.Row(1, codesOf(1));
  }

  // Pass the start, and the gate driver's outputs before the first row, with
  // nothing driven. The start goes with the first rising edge of the frame,
  // whichever edge that is.
  bool started = false;
  for (std::uint16_t passed = 0; passed < timing.rowsBeforeFirst; ++passed) {
    GatePulse(lines, !started, timing.gapUs, timing.gapUs);
    started = true;
  }

  std::uint32_t late = 0;
  for (std::uint16_t row = 0; row < rows; ++row) {
    // The gate clock is low here, so a frame that ends drives no row.
    if (!lines.WaitShifted()) {
      return late;
    }
    lines.Latch();
    // This row's edge: the gate driver moves onto the row, which is driven
    // with the codes just latched while the next row is shifted in.
    if (!started) {
      lines.SetStart(false);
    }
    lines.SetGateClock(true);
    const std::uint64_t rose = lines.NowUs();
    if (!started) {
      lines.SetStart(true);
      started = true;
    }
    // Begin sending the next row, which is already made, at once, so that
    // sending begins at the rising edge however long making takes. Then make
    // the row after it in this row's buffer, whose codes are latched and no
    // longer being sent.
    if (row + 1 < rows) {
      lines.ShiftRow(codesOf(row + 1U));
      if (row + 2 < rows) {
        source.Row(static_cast<std::uint16_t>(row + 2), codesOf(row));
      }
    } else {
      lines.ShiftRow(idle);
    }
    const std::uint64_t deadline = rose + timing.rowUs;
    const std::uint64_t ready = lines.NowUs();
    lines.WaitUntil(deadline);
    lines.SetGateClock(false);
    const std::uint64_t next = lines.NowUs() + timing.gapUs;
    // Use the existing clock sample. Do the accounting with the gate low.
    if (ready > deadline) {
      ++late;
      if (summary != nullptr) {
        const auto us = static_cast<std::uint32_t>(ready - deadline);
        summary->totalUs += us;
        summary->over2Us += us > 2 ? 1U : 0U;
        summary->over10Us += us > 10 ? 1U : 0U;
        if (us > summary->maxUs) {
          summary->maxUs = us;
          summary->maxAtUs = static_cast<std::uint32_t>(ready);
          summary->maxFrame = summary->frames;
          summary->maxRow = row;
        }
      }
    }
    lines.WaitUntil(next);
  }
  if (summary != nullptr) {
    ++summary->frames;
  }

  // Drive nothing while the gate driver moves past the last row.
  if (!lines.WaitShifted()) {
    return late;
  }
  lines.Latch();
  GatePulse(lines, false, timing.gapUs, timing.gapUs);
  return late;
}

}  // namespace bn::hw
