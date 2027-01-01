#pragma once

#include <cstdint>
#include <span>

// Sends one frame of a refresh to a panel without a controller chip.
// docs/panel-and-buttons.md explains frames (Refreshing the panel), and what
// happens if a row is late (Row timing and bus failures).
//
// The panel has two kinds of driver:
//
//  - The gate driver selects the row that is driven. A rising edge of its clock
//    (CKV) while its start line (STV) is low selects its first output. Each
//    later rising edge selects the next output. The row is driven while the
//    clock is high.
//  - The source driver drives the columns. Its own clock (CKH) shifts a row of
//    codes (hw/drive_codes.h) into it while its start line (STH) is low. A
//    pulse of its latch (LE) then makes it drive those codes.
//
// So ClockFrame() sends a row's codes while the panel drives the previous row,
// and latches them just before the clock edge that selects their row. A frame
// begins and ends with codes that drive nothing, while the gate driver steps
// through outputs that are not rows of the panel. The order of the signals
// follows epdiy's for the ED047TC1 (THIRD_PARTY.md).

namespace bn::hw {

// The panel's lines. The firmware implements them in hw/s3panel/panel_bus.h,
// and tests/unit/hw/frame_clock_test.cpp with a model of the two drivers.
class PanelLines {
 public:
  // Sets STV. While it is low, the next rising edge of the gate clock selects
  // the gate driver's first output.
  virtual void SetStart(bool high) noexcept = 0;
  // Sets CKV, the gate driver's clock.
  virtual void SetGateClock(bool high) noexcept = 0;
  // Pulses LE, so that the source driver drives the codes that it last
  // received.
  virtual void Latch() noexcept = 0;
  // Begins to shift a row of codes into the source driver. The caller must
  // leave `codes` unchanged until WaitShifted() returns.
  virtual void ShiftRow(std::span<const std::uint8_t> codes) noexcept = 0;
  // Waits until the source driver has received the last row, or for a limited
  // time. Returns false if the lines accept no more rows, so that the frame
  // must end.
  [[nodiscard]] virtual bool WaitShifted() noexcept = 0;
  // NowUs() returns the time, and WaitUntil() waits until NowUs() reaches `us`.
  virtual std::uint64_t NowUs() noexcept = 0;
  virtual void WaitUntil(std::uint64_t us) noexcept = 0;

 protected:
  ~PanelLines() = default;
};

// Makes the codes of a frame's rows. ClockFrame() requests rows 0 and 1 before
// the panel drives the first row, and then row n + 2 while the panel drives row
// n. Row() must finish well within FrameTiming::rowUs. If it takes longer, the
// panel drives row n for too long.
class FrameRows {
 public:
  virtual void Row(std::uint16_t row, std::span<std::uint8_t> codes) noexcept = 0;

 protected:
  ~FrameRows() = default;
};

struct FrameTiming {
  // How long the panel drives each row, which determines how far a frame moves
  // a pixel.
  std::uint32_t rowUs = 10;
  // The minimum time the gate clock stays low between rows.
  std::uint32_t gapUs = 1;
  // How many outputs the gate driver has before the panel's first row.
  std::uint16_t rowsBeforeFirst = 0;
};

// How late the rows of a refresh were. A row is late if ClockFrame() finishes
// its work on the next two rows after the row's deadline. The times measure
// that delay, not the length of the row's gate pulse. Frames and rows count
// from 0.
//
// maxAtUs, maxFrame, and maxRow describe the row with the longest delay, or the
// first of several such rows. They mean something only if maxUs is not 0.
struct RowLateness {
  std::uint32_t totalUs = 0;
  std::uint32_t maxUs = 0;
  std::uint32_t maxAtUs = 0;  // When the work on the next two rows finished.
  std::uint32_t maxFrame = 0;
  std::uint16_t maxRow = 0;
  std::uint32_t over2Us = 0;   // The rows that were more than 2 us late.
  std::uint32_t over10Us = 0;  // The rows that were more than 10 us late.
  std::uint32_t frames = 0;
};

// Sends one frame of `rows` rows, whose codes come from `source`. `first` and
// `second` are buffers for the codes, and `idle` holds codes that drive
// nothing. Each must be as long as a row.
//
// Returns how many rows were late (RowLateness), and so were driven for too
// long. To collect the details of a whole refresh, zero a `summary` before the
// first frame and pass it with every frame.
//
// If WaitShifted() returns false, the frame ends at once. The gate clock is
// then low, so the panel drives no row, and the caller must switch the panel
// off.
[[nodiscard]] std::uint32_t ClockFrame(PanelLines& lines, FrameRows& source, std::uint16_t rows,
                                       std::span<std::uint8_t> first, std::span<std::uint8_t> second,
                                       std::span<const std::uint8_t> idle, const FrameTiming& timing,
                                       RowLateness* summary = nullptr) noexcept;

}  // namespace bn::hw
