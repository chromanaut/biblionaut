#pragma once

#include <cstdint>
#include <span>

// One frame of a refresh on a panel with no controller of its own, as the
// lines that make it: the processor sends every row of every frame itself.
//
// The panel has two kinds of driver. The gate driver chooses which row is
// driven: a low start line (STV) at a rising edge of its clock (CKV) starts
// it at its first output, and each rising edge after moves it on by one; the
// row chosen is driven while the clock stays high. The source driver drives
// the columns: a row of codes (hw/drive_codes.h) is shifted into it, on its
// own clock (CKH) while its start line (STH) is low, and taken as what it
// drives by a pulse of its latch (LE).
//
// So the rows are sent a step ahead: the codes for a row are shifted in
// while the row before it is driven, and latched just before its own clock
// edge. A frame begins with codes that drive nothing, latched before the
// start, so that the rows the gate driver passes on its way to the first
// (`rowsBeforeFirst`, its outputs that no row is wired to) are not driven;
// and it ends with them, latched after the last row, so that nothing is
// driven while the start runs off the gate driver's end. The order follows
// epdiy's on the ED047TC1 (THIRD_PARTY.md); the code is our own.
//
// The lines are an interface, so that a frame can be clocked into a model of
// the drivers on the desktop (tests/unit/hw/frame_clock_test.cpp) as into
// the panel on a device (hw/t5/panel_bus.h).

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
  // before it is done; the codes stay as they are until WaitShifted().
  virtual void ShiftRow(std::span<const std::uint8_t> codes) noexcept = 0;
  // Returns once the row last begun is shifted in.
  virtual void WaitShifted() noexcept = 0;
  // The clock, in microseconds, and a wait until it reads `us` or later.
  virtual std::uint64_t NowUs() noexcept = 0;
  virtual void WaitUntil(std::uint64_t us) noexcept = 0;

 protected:
  ~PanelLines() = default;
};

// Where a frame's rows come from: the codes for row `row`, made into `codes`
// (as many bytes as a row takes). Rows 0 and 1 are asked for before the
// frame begins, and each row after while the row two before it is driven,
// once the row between has begun to be sent: so a row's sending always
// begins as the row before it begins to be driven, however long making
// takes, and its port's word that it is in comes at the same point of every
// row. Making has to be done well inside the time a row is driven
// (FrameTiming::rowUs): a row it keeps longer is driven longer.
class FrameRows {
 public:
  virtual void Row(std::uint16_t row, std::span<std::uint8_t> codes) noexcept = 0;

 protected:
  ~FrameRows() = default;
};

struct FrameTiming {
  // How long each row is driven: the gate clock high. It is how far a frame
  // moves a pixel, and the most of a frame's time.
  std::uint32_t rowUs = 10;
  // The gate clock low between rows, at the least.
  std::uint32_t gapUs = 1;
  // The gate driver's outputs before the panel's first row.
  std::uint16_t rowsBeforeFirst = 0;
};

// Sends one frame of `rows` rows, the codes of each from `source`, through
// `lines`. `first` and `second` hold a row of codes each, the even rows' and
// the odd rows', one sent while the other waits or is made; `idle` holds a
// row of codes that drive nothing. Each is as long as a row; the caller sees
// they are. Returns how many rows were driven longer than their time,
// because beginning to send the next row or making the one after took
// longer: 0 unless the source or the lines are too slow for the timing.
[[nodiscard]] std::uint32_t ClockFrame(PanelLines& lines, FrameRows& source, std::uint16_t rows,
                                       std::span<std::uint8_t> first, std::span<std::uint8_t> second,
                                       std::span<const std::uint8_t> idle, const FrameTiming& timing) noexcept;

}  // namespace bn::hw
