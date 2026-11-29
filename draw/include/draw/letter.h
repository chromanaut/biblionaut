#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include "draw/fill.h"
#include "draw/fixed.h"
#include "draw/font.h"

// A large letter, filled from its outline at whatever size is asked: the
// capital that stands beside the first lines of a paragraph, which is three
// times the size text is read at, or five, and of a size that depends on
// how far apart the lines are. A fonts image has pictures of its glyphs at
// the sizes text is read at and no others; for such a letter it has the
// glyph's outline (draw/font.h, draw/outline.h), and this makes the picture
// of it when it is wanted.
//
// The picture is a glyph's (draw/font.h): rows from the top, two bits a
// pixel, 0 for paper and 3 for full ink, so that whatever draws a glyph
// draws it. It is as wide and as high as the outline's box comes to in
// whole pixels at the size, 255 either way at the most, and is placed from
// the pen and the baseline as a glyph's is. A pixel takes as much ink as
// the outline covers of it, to the nearest third, as `bn-font` makes a
// glyph's grays.
//
// Nothing is moved to the pixels, as the outlines of text are when their
// pictures are made: at these sizes a letter does not need it.
//
// The memory is the caller's: the picture, and what the filling works in
// (draw/fill.h), which is two bytes a pixel and four a row for cells and a
// byte a pixel of gray, for as many rows as are filled at once. With less
// than a letter's height of it, the letter is filled a strip of rows at a
// time, the outline gone through once for each, and comes out the same
// however many rows a strip is. A strip is kMostStripRows at the most.
//
// One step fills one strip. It goes through the outline once, which is
// OutlineReader::kMostPoints points at the most; a curve becomes no more
// lines than it takes to stay within a quarter of a pixel of it, in a
// picture 255 pixels either way; and it looks at each pixel of the strip
// twice. So a step's work is bounded whatever the outline says, and an
// outline of a font is a few dozen points.
//
// Used by one task.

namespace bn::draw {

// What a letter comes to at a size.
struct LetterMeasures {
  std::uint16_t advance = 0;  // How far it moves the pen, in quarters of a pixel.
  std::uint8_t width = 0;     // Its picture's size in pixels: nothing, for a glyph with nothing to draw.
  std::uint8_t height = 0;
  std::int16_t left = 0;  // Pixels from the pen to the picture's left edge,
  std::int16_t top = 0;   // and from the baseline up to its top row.
};

// How measuring or drawing a letter has gone.
enum class LetterStatus : std::uint8_t {
  kOk = 0,
  kNotBegun,  // Begin() has not been called, or refused.
  kBadSize,   // No units to the em, or a size that is none or beyond kMostSize.
  kDamaged,   // The bytes are not an outline.
  kTooLarge,  // Its picture would be more than 255 pixels across or down.
  kNoMemory,  // The picture is too small for it, or there are not cells and gray for one row.
};

// The name of a status, for diagnostics: "ok", "not begun", ...
const char* LetterStatusName(LetterStatus status) noexcept;

class LetterPainter {
 public:
  // The most rows filled at once.
  static constexpr std::size_t kMostStripRows = 16;
  // The largest size, in pixels to the em.
  static constexpr Fixed kMostSize = 1024 * kFixedOne;

  // The cells and the gray for filling a letter `width` pixels wide `rows`
  // rows at a time.
  static constexpr std::size_t CellsFor(std::size_t width, std::size_t rows) noexcept {
    return Filler::CellsFor(width, rows);
  }
  static constexpr std::size_t GrayFor(std::size_t width, std::size_t rows) noexcept { return width * rows; }

  // What `glyph`, of a face with `units` to the em, comes to at `size`
  // pixels to the em, which need not be a whole number. Nothing is drawn.
  // It goes through the outline once.
  [[nodiscard]] static LetterStatus Measure(const OutlineGlyph& glyph, std::uint16_t units, Fixed size,
                                            LetterMeasures& measures) noexcept;

  // How high a capital of a face is at `size`, in 64ths of a pixel; and the
  // size at which its capitals are `height` 64ths of a pixel high, which is
  // nothing for a face that says nothing of its capitals, and is held to
  // kMostSize.
  static std::uint32_t CapitalsAt(const OutlineFace& face, Fixed size) noexcept;
  static Fixed SizeForCapitals(const OutlineFace& face, std::uint32_t height) noexcept;

  // `cells` and `gray` are what the filling works in, for as long as this
  // is in use.
  LetterPainter(std::span<std::int16_t> cells, std::span<std::uint8_t> gray) noexcept;

  // Begins the picture of `glyph` at `size`, in `picture`, whose first
  // PictureBytes() of the letter's width and height are cleared and then
  // drawn into. The glyph's outline has to stay where it is until the
  // picture is done. Then Step(), until it says there is no more.
  [[nodiscard]] LetterStatus Begin(const OutlineGlyph& glyph, std::uint16_t units, Fixed size,
                                   std::span<std::uint8_t> picture) noexcept;
  // Fills the next strip. True if there is more to do; false once the
  // picture is done, or the outline turned out not to be one: Status().
  [[nodiscard]] bool Step() noexcept;
  LetterStatus Status() const noexcept { return status_; }

  // What the letter begun comes to.
  const LetterMeasures& Measures() const noexcept { return measures_; }
  // How many rows are filled at once, of the letter begun.
  std::size_t StripRows() const noexcept { return stripRows_; }
  // What the picture has cost so far: lines of the outline given to the
  // filler, cells it added to, and pixels it looked at.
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
