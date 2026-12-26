#pragma once

#include <cstdint>
#include <span>

// One frame of a refresh on a panel that has no controller, sent by driving
// the panel's lines: the processor sends every row of every frame itself.
//
// The panel has two kinds of driver. The gate driver selects which row is
// driven. A low start line (STV) at a rising edge of the gate clock (CKV)
// starts the gate driver at its first output, and each later rising edge
// advances it by one output. The selected row is driven while the clock
// stays high. The source driver drives the columns. A row of codes
// (hw/drive_codes.h) is shifted into it on its own clock (CKH) while its
// start line (STH) is low, and a pulse of its latch (LE) makes that row what
// it drives.
//
// So the rows are sent one step ahead: the codes for a row are shifted in
// while the row before it is driven, and latched just before the row's own
// clock edge. A frame begins with codes that drive nothing, latched before
// the start, so that the gate driver drives nothing at the outputs it passes
// on its way to the first row (`rowsBeforeFirst`, outputs that no row is
// wired to). The frame also ends with those codes, latched after the last
// row, so that nothing is driven while the start runs off the end of the
// gate driver. The order follows epdiy's on the ED047TC1 (THIRD_PARTY.md);
// the code is our own.
//
// The lines are an interface, so that the same code can clock a frame into a
// model of the drivers on the desktop (tests/unit/hw/frame_clock_test.cpp)
// and into the panel on a device (hw/s3panel/panel_bus.h).

namespace bn::hw {

// The lines, as a port drives them.
class PanelLines {
 public:
  // STV: low starts the gate driver at its first output, at the next
  // rising edge of its clock.
  virtual void SetStart(bool high) noexcept = 0;
  // CKV, the gate driver's clock.
  virtual void SetGateClock(bool high) noexcept = 0;
  // A pulse of LE: what was shifted in last becomes what the source driver
  // drives.
  virtual void Latch() noexcept = 0;
  // Begins shifting a row of codes into the source driver, and may return
  // before the shift is done. The caller leaves the codes unchanged until
  // WaitShifted().
  virtual void ShiftRow(std::span<const std::uint8_t> codes) noexcept = 0;
  // Returns once the row most recently begun has been shifted in, or once the
  // port has waited for it long enough. Returns false if the frame is to end
  // here, because the lines no longer take rows.
  [[nodiscard]] virtual bool WaitShifted() noexcept = 0;
  // The clock, in microseconds, and a wait until it reads `us` or later.
  virtual std::uint64_t NowUs() noexcept = 0;
  virtual void WaitUntil(std::uint64_t us) noexcept = 0;

 protected:
  ~PanelLines() = default;
};

// The source of a frame's rows: Row() writes the codes for row `row` into
// `codes` (as many bytes as a row needs). ClockFrame() requests rows 0 and 1
// before the frame begins, and each later row while the row two before
// it is driven, once the row between them has begun to be sent. So sending a
// row always begins as the row before it begins to be driven, however long
// Row() takes, and the port reports that the row is shifted in at the same
// point of every row. Row() must finish well within the time a row is driven
// (FrameTiming::rowUs): if it takes longer, the row being driven is driven
// longer.
class FrameRows {
 public:
  virtual void Row(std::uint16_t row, std::span<std::uint8_t> codes) noexcept = 0;

 protected:
  ~FrameRows() = default;
};

struct FrameTiming {
  // How long each row is driven, with the gate clock high. It sets how far a
  // frame moves a pixel, and takes most of a frame's time.
  std::uint32_t rowUs = 10;
  // The minimum time the gate clock stays low between rows.
  std::uint32_t gapUs = 1;
  // The gate driver's outputs before the panel's first row.
  std::uint16_t rowsBeforeFirst = 0;
};

// One refresh, across all of its frames. A miss measures how late the
// work finished, not the width of the gate pulse. The first maximum wins.
// Frame and driven row are zero-based. The position and time are meaningful
// only when maxUs is nonzero.
struct RowLateness {
  std::uint32_t totalUs = 0;
  std::uint32_t maxUs = 0;
  std::uint32_t maxAtUs = 0;
  std::uint32_t maxFrame = 0;
  std::uint16_t maxRow = 0;
  std::uint32_t over2Us = 0;
  std::uint32_t over10Us = 0;
  std::uint32_t frames = 0;
};

// Sends one frame of `rows` rows through `lines`, with the codes for each row
// from `source`. `first` and `second` each hold a row of codes, for the even
// rows and the odd rows: one is sent while the other waits or is being made.
// `idle` holds a row of codes that drive nothing. The caller ensures that
// each is as long as a row. Returns how many rows were driven longer than
// their time because beginning to send the next row, or making the one after
// it, took longer: 0 unless the source or the lines are too slow for the
// timing. Pass the same zero-initialized summary through all frames of a
// refresh to collect the distribution and the worst miss.
//
// If WaitShifted() returns false, the frame ends at once. The gate clock is
// low then, so no row is driven, and the port switches the panel off.
[[nodiscard]] std::uint32_t ClockFrame(PanelLines& lines, FrameRows& source, std::uint16_t rows,
                                       std::span<std::uint8_t> first, std::span<std::uint8_t> second,
                                       std::span<const std::uint8_t> idle, const FrameTiming& timing,
                                       RowLateness* summary = nullptr) noexcept;

}  // namespace bn::hw
