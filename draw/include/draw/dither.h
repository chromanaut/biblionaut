#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace bn::draw {

// Reduces a picture of 256 grays to the evenly spaced levels that a panel can
// show, one row at a time. docs/pictures.md explains the design.
//
// Each pixel becomes the level nearest to the sum of its gray and the error
// that earlier pixels passed to it. The difference between that sum and the
// level is the pixel's own error. The ditherer passes it to the next pixel in
// the row and to the three nearest pixels in the row below (Floyd-Steinberg
// error diffusion). An area therefore keeps about the same average gray.
//
// Call Begin(), and then pass every row of the picture to Row(), from the top.
// The ditherer carries the error from one call to the next, so the caller can
// produce the picture in strips.
//
// Used by one task at a time.
class Ditherer {
 public:
  static constexpr std::uint32_t kMostLevels = 256;
  static constexpr std::size_t kMostWidth = 16384;

  // Returns how many values the errors of a picture `width` pixels wide need.
  static constexpr std::size_t ErrorsFor(std::size_t width) noexcept { return 2 * (width + 2); }

  // Begins a picture `width` pixels wide, in `levels` levels. `errors` must
  // last until the last row. Returns false if `width` is not from 1 to
  // kMostWidth, if `levels` is not from 2 to kMostLevels, or if `errors` holds
  // fewer than ErrorsFor(width) values.
  [[nodiscard]] bool Begin(std::size_t width, std::uint32_t levels, std::span<std::int16_t> errors) noexcept;

  // Replaces each pixel of the next row with the gray of its level. Returns
  // false, and changes nothing, if the row does not have the width that Begin()
  // received, or if Begin() returned false.
  [[nodiscard]] bool Row(std::span<std::uint8_t> row) noexcept;

 private:
  std::span<std::int16_t> errors_;  // The errors of this row and of the next, each with an extra value at both ends.
  std::size_t width_ = 0;
  std::uint32_t levels_ = 0;
  std::array<std::uint8_t, kMostLevels> grays_{};  // The gray of each level.
};

}  // namespace bn::draw
