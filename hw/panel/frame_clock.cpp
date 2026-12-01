#include "hw/frame_clock.h"

namespace bn::hw {

namespace {

// A pulse of the gate clock that drives what is latched for `highUs`, with
// the start line low at its rising edge if `start`.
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
                         std::span<std::uint8_t> second, std::span<const std::uint8_t> idle,
                         const FrameTiming& timing) noexcept {
  // Row `row`'s codes are made in `first` if it is even and `second` if it
  // is odd: a row's are sent from one while the next row's wait in the
  // other.
  const auto codesOf = [first, second](std::uint32_t row) { return row % 2 == 0 ? first : second; };

  // Nothing driven until the first row: codes that drive nothing latched,
  // and the first row's shifted in behind them, the second's made.
  lines.ShiftRow(idle);
  lines.WaitShifted();
  lines.Latch();
  if (rows > 0) {
    source.Row(0, codesOf(0));
    lines.ShiftRow(codesOf(0));
  }
  if (rows > 1) {
    source.Row(1, codesOf(1));
  }

  // The start, and the gate driver's outputs before the first row, passed
  // with nothing driven. The start goes with the first rising edge of the
  // frame, whichever that is.
  bool started = false;
  for (std::uint16_t passed = 0; passed < timing.rowsBeforeFirst; ++passed) {
    GatePulse(lines, !started, timing.gapUs, timing.gapUs);
    started = true;
  }

  std::uint32_t late = 0;
  for (std::uint16_t row = 0; row < rows; ++row) {
    lines.WaitShifted();
    lines.Latch();
    // This row's edge: the gate driver moves onto it, and it is driven
    // with what was just latched while the next row is shifted in.
    if (!started) {
      lines.SetStart(false);
    }
    lines.SetGateClock(true);
    const std::uint64_t rose = lines.NowUs();
    if (!started) {
      lines.SetStart(true);
      started = true;
    }
    // The next row, made already, begins to be sent at once, so that its
    // sending begins at the rise however long making takes; then the row
    // after it is made where this row's codes were, which are latched and
    // no longer sent from.
    if (row + 1 < rows) {
      lines.ShiftRow(codesOf(row + 1U));
      if (row + 2 < rows) {
        source.Row(static_cast<std::uint16_t>(row + 2), codesOf(row));
      }
    } else {
      lines.ShiftRow(idle);
    }
    if (lines.NowUs() > rose + timing.rowUs) {
      ++late;
    }
    lines.WaitUntil(rose + timing.rowUs);
    lines.SetGateClock(false);
    lines.WaitUntil(lines.NowUs() + timing.gapUs);
  }

  // Nothing driven while the gate driver moves past the last row.
  lines.WaitShifted();
  lines.Latch();
  GatePulse(lines, false, timing.gapUs, timing.gapUs);
  return late;
}

}  // namespace bn::hw
