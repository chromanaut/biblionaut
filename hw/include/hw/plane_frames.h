#pragma once

#include <cstdint>
#include <span>

#include "core/display.h"
#include "hw/drive_codes.h"
#include "hw/frame_clock.h"

// A frame's rows made from a panel's two planes (hw/soft_planes.h): each
// pixel driven by a table, from what one plane holds to what the other
// holds, in a panel's order of pixels. What a refresh of a panel driven
// frame by frame sends, frame after frame.

namespace bn::hw {

// A refresh's frames of one kind: `frames` frames, each pixel driven by
// `table`.
struct RefreshPhase {
  DriveTable table;
  std::uint16_t frames = 0;
};

class PlaneFrameRows final : public FrameRows {
 public:
  // Rows of `size`, from `from` (what the panel shows) to `to` (what it is
  // to show), each size.RowBytes() * size.height bytes. A table that drives
  // every pixel the same way, whatever it shows, makes its rows without
  // reading the planes.
  PlaneFrameRows(const DriveTable& table, PixelOrder order, core::DisplaySize size, std::span<const std::uint8_t> from,
                 std::span<const std::uint8_t> to) noexcept;

  // The codes for row `row` into the first DriveRowBytes(size.width) bytes
  // of `codes`; the rest of `codes` is left as it is. A row past the
  // panel's, or planes too short for it, is given nothing.
  void Row(std::uint16_t row, std::span<std::uint8_t> codes) noexcept override;

 private:
  DriveRows rows_;
  core::DisplaySize size_;
  std::span<const std::uint8_t> from_;
  std::span<const std::uint8_t> to_;
  bool flat_;
  std::uint8_t flatByte_;
};

}  // namespace bn::hw
