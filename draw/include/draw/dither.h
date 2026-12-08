#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

namespace bn::draw {

// Reduces a picture of 256 grays to fewer levels, one row at a time, for a
// panel that shows only that many: two on a panel driven in black and white,
// four or more on one driven in grays. The panel determines the number; the
// ditherer assumes none.
//
// Each pixel becomes the level nearest to its gray plus the error diffused
// to it; the levels are evenly spaced from black to white. The ditherer
// diffuses the remaining error to the pixels after and below the pixel, as
// Floyd and Steinberg did: seven sixteenths to the next pixel in its row,
// and three, five and one sixteenths to the three pixels below. So over any
// patch the levels come out, on average, as light as the grays were, and a
// gray between two levels becomes a mixture of the two. Black and white,
// and any gray that is exactly one of the levels, stay unchanged where no
// error is diffused to them.
//
// The caller passes the rows in order from the top, as a picture drawn in
// strips produces them: the ditherer carries the error diffused down from
// the last row of one strip into the first row of the next. The caller
// supplies the memory for the error (ErrorsFor()); the object itself holds
// the gray of each level, 256 bytes, and little else. Used by one task.
//
// The ditherer skips a pixel that is white or black with no error diffused
// to it: the pixel is already a level and leaves no error to diffuse. Such
// pixels are most of a page of text or of a drawing.
class Ditherer {
 public:
  // The most levels, and the widest row.
  static constexpr std::uint32_t kMostLevels = 256;
  static constexpr std::size_t kMostWidth = 16384;

  static constexpr std::size_t ErrorsFor(std::size_t width) noexcept { return 2 * (width + 2); }

  // Begins a picture `width` pixels wide, in `levels` levels. Returns false
  // if the ditherer does not support the width or the levels (from 2 to
  // kMostLevels), or if `errors` has less room than ErrorsFor(width).
  [[nodiscard]] bool Begin(std::size_t width, std::uint32_t levels, std::span<std::int16_t> errors) noexcept;

  // Reduces the next row down, `width` grays, to the levels in place: each
  // pixel is then the gray of its level. Returns false, changing nothing, if
  // the row is not that wide or Begin() returned false.
  [[nodiscard]] bool Row(std::span<std::uint8_t> row) noexcept;

 private:
  std::span<std::int16_t> errors_;  // Two rows, each a pixel wider at either end: this row's and the next row's.
  std::size_t width_ = 0;
  std::uint32_t levels_ = 0;
  std::array<std::uint8_t, kMostLevels> grays_{};  // The gray of each level, computed once.
};

}  // namespace bn::draw
