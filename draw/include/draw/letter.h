#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>

#include "draw/fill.h"
#include "draw/fixed.h"
#include "draw/font.h"

// A large letter, filled from its outline at whatever size the caller requests:
// the drop cap that stands beside the first lines of a paragraph, three or five
// times the size of the text, at a size that depends on the line spacing. A
// fonts image has pictures of its glyphs at the reading sizes and no others;
// for such a letter, it has the glyph's outline (draw/font.h, draw/outline.h),
// and the painter makes the letter's picture from the outline when the caller
// needs it.
//
// The picture is in a glyph's format (draw/font.h): rows from the top, two bits
// per pixel, 0 for paper and 3 for full ink, so that any code that draws a
// glyph can draw it. Its width and height are those of the outline's bounding
// box at the size, in whole pixels, at most 255 in each direction, and it is
// placed relative to the pen and the baseline as a glyph's picture is. Each
// pixel receives as much ink as the outline covers of it, to the nearest third,
// as `bn-font` computes a glyph's grays.
//
// The painter aligns nothing to the pixel grid, unlike `bn-font`, which aligns
// the outlines of text when it makes their pictures: at these sizes, a letter
// does not need it.
//
// The caller provides the memory: the picture, and the filler's working memory
// (draw/fill.h), which is two bytes per pixel and four bytes per row for cells,
// plus a byte per pixel for gray, for as many rows as the painter fills at
// once. With less than a letter's height of working memory, the painter fills
// the letter one strip of rows at a time, reading the outline once for each
// strip, and the letter comes out the same however many rows a strip has.
// A strip has at most kMostStripRows rows.
//
// One step fills one strip. It reads the outline once, and an outline
// has at most OutlineReader::kMostPoints points. The flattener divides a curve
// into no more lines than it needs to stay within a quarter of a pixel of the
// curve, in a picture at most 255 pixels in each direction. The step examines
// each pixel of the strip twice. So a step's work is bounded whatever the
// outline holds, and a font's outline has a few dozen points.
//
// Used by one task.

namespace bn::draw {

// A letter's measurements at a size.
struct LetterMeasures {
  std::uint16_t advance = 0;  // How far it moves the pen, in quarters of a pixel.
  std::uint8_t width = 0;     // Its picture's size in pixels: 0 for a glyph with nothing to draw.
  std::uint8_t height = 0;
  std::int16_t left = 0;  // Pixels from the pen to the picture's left edge,
  std::int16_t top = 0;   // and from the baseline up to its top row.
};

// The result of measuring or drawing a letter.
enum class LetterStatus : std::uint8_t {
  kOk = 0,
  kNotBegun,  // Begin() has not been called, or it failed.
  kBadSize,   // Zero units per em, or a size that is not positive or is beyond kMostSize.
  kDamaged,   // The bytes are not an outline.
  kTooLarge,  // Its picture would be more than 255 pixels across or down.
  kNoMemory,  // The picture is too small for the letter, or there are not enough cells and gray for one row.
};

// The name of a status, for diagnostics: "ok", "not begun", ...
const char* LetterStatusName(LetterStatus status) noexcept;

class LetterPainter {
 public:
  // The most rows filled at once.
  static constexpr std::size_t kMostStripRows = 16;
  // The largest size, in pixels per em.
  static constexpr Fixed kMostSize = 1024 * kFixedOne;

  // The cells and the gray needed to fill a letter `width` pixels wide `rows`
  // rows at a time.
  static constexpr std::size_t CellsFor(std::size_t width, std::size_t rows) noexcept {
    return Filler::CellsFor(width, rows);
  }
  static constexpr std::size_t GrayFor(std::size_t width, std::size_t rows) noexcept { return width * rows; }

  // Measures `glyph`, of a face with `units` units per em, at `size` pixels per
  // em, which need not be a whole number, without drawing it. It reads the
  // outline once.
  [[nodiscard]] static std::expected<LetterMeasures, LetterStatus> Measure(const OutlineGlyph& glyph,
                                                                           std::uint16_t units, Fixed size) noexcept;

  // The height of a face's capitals at `size`, in 64ths of a pixel; and the
  // size at which its capitals are `height` 64ths of a pixel high, which is 0
  // for a face that does not record its cap height, and is at most kMostSize.
  static std::uint32_t CapitalsAt(const OutlineFace& face, Fixed size) noexcept;
  static Fixed SizeForCapitals(const OutlineFace& face, std::uint32_t height) noexcept;

  // `cells` and `gray` are the filler's working memory, for as long as the
  // painter is in use.
  LetterPainter(std::span<std::int16_t> cells, std::span<std::uint8_t> gray) noexcept;

  // Begins drawing `glyph` at `size` into `picture`. It clears the first
  // PictureBytes() bytes of `picture`, for the letter's width and height, and
  // Step() draws into them. The glyph's outline must stay where it is until the
  // picture is done. Then call Step() until it returns false.
  [[nodiscard]] LetterStatus Begin(const OutlineGlyph& glyph, std::uint16_t units, Fixed size,
                                   std::span<std::uint8_t> picture) noexcept;
  // Fills the next strip. True if there is more to do; false once the picture
  // is done, or once the outline turns out to be invalid: see Status().
  [[nodiscard]] bool Step() noexcept;
  LetterStatus Status() const noexcept { return status_; }

  // The measurements of the letter that Begin() began.
  const LetterMeasures& Measures() const noexcept { return measures_; }
  // How many rows of the begun letter Step() fills at once.
  std::size_t StripRows() const noexcept { return stripRows_; }
  // What the picture has cost so far: the outline's lines passed to the filler,
  // the cells that the filler added to, and the pixels it examined.
  std::uint32_t Lines() const noexcept { return lines_; }
  std::uint32_t CellsTouched() const noexcept { return cellsTouched_; }
  std::uint32_t PixelsVisited() const noexcept { return pixelsVisited_; }

 private:
  std::span<std::int16_t> cells_;
  std::span<std::uint8_t> gray_;
  std::span<const std::uint8_t> outline_;
  std::span<std::uint8_t> picture_;
  LetterMeasures measures_;
  Matrix matrix_;
  LetterStatus status_ = LetterStatus::kNotBegun;
  std::size_t stripRows_ = 0;
  std::size_t row_ = 0;  // The first row not yet filled.
  bool drawing_ = false;
  std::uint32_t lines_ = 0;
  std::uint32_t cellsTouched_ = 0;
  std::uint32_t pixelsVisited_ = 0;
};

}  // namespace bn::draw
