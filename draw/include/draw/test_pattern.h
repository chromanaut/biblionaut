#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

namespace bn::draw {

// Renders a test picture for a panel, a band of rows at a time. Each part of
// the picture shows a kind of fault:
//
//   - The frame at the edge shows if the picture is shifted or cut off.
//   - The diagonal breaks if rows are out of order, or a band is misplaced.
//   - The strip at the left changes color every 80 rows, which is the height of
//     the bands that the pattern viewer sends to the panel.
//   - The letter F, the solid square, and the hollow square are near three
//     corners, and show if the picture is mirrored or rotated.
//   - The squares of fine lines, checks, and dots show if the bits of a byte
//     are in the wrong order, and how cleanly the panel shows single pixels.
//   - The four boxes and the striped block change with each step, to test
//     refreshes that drive only the pixels that change.
//
// The positions are for 800 by 480 pixels. At a smaller size, the picture's
// edge cuts off some of the parts.
class TestPattern {
 public:
  // Steps run from 1 to kStepCount.
  static constexpr std::uint8_t kStepCount = 4;

  constexpr TestPattern(std::uint16_t width, std::uint16_t height, std::uint8_t step) noexcept
      : width_(width), height_(height), step_(step) {}

  // Returns the number of bytes in a row, with one bit per pixel.
  constexpr std::size_t RowBytes() const noexcept { return (static_cast<std::size_t>(width_) + 7) / 8; }

  // Renders as many complete rows as fit in `out`, from row `firstRow` on. The
  // top bit of a row's first byte is the leftmost pixel, and a set bit is
  // white. Rows below the picture are white.
  void RenderRows(std::uint16_t firstRow, std::span<std::uint8_t> out) const noexcept;

 private:
  std::uint16_t width_;
  std::uint16_t height_;
  std::uint8_t step_;
};

}  // namespace bn::draw
