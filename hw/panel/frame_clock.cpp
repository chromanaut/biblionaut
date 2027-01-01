#include "hw/frame_clock.h"

namespace bn::hw {

namespace {

// Pulses the gate clock, high for `highUs` and then low for `gapUs`. If `start`
// is true, the start line is low at the rising edge.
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
  // One buffer holds the codes that are being sent, and the other the codes of
  // the next row.
  const auto codesOf = [first, second](std::uint32_t row) { return row % 2 == 0 ? first : second; };

  // Latch codes that drive nothing until the first row.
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

  // Step through the gate driver's outputs before the first row. The start line
  // must be low at the first rising edge of the frame. If there are no such
  // outputs, that is the first row's edge.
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
    // This rising edge selects the row, and the panel drives it with the codes
    // just latched.
    if (!started) {
      lines.SetStart(false);
    }
    lines.SetGateClock(true);
    const std::uint64_t rose = lines.NowUs();
    if (!started) {
      lines.SetStart(true);
      started = true;
    }
    // Send the next row first, so that the transfer begins at the rising edge
    // even if making a row takes long. Then make the row after the next one. It
    // goes into the current row's buffer, which is free because the source
    // driver has latched its codes.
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
    // Count while the gate clock is low, so that the count does not lengthen
    // the row.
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
