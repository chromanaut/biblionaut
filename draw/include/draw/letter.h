#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>

#include "draw/fill.h"
#include "draw/fixed.h"
#include "draw/font.h"

namespace bn::draw {

// The measurements of a letter at a size.
struct LetterMeasures {
  std::uint16_t advance = 0;  // The distance to the next letter's pen position, in quarters of a pixel.
  std::uint8_t width = 0;     // The size of the bitmap in pixels, or 0 if there is nothing to draw.
  std::uint8_t height = 0;
  std::int16_t left = 0;  // The distance from the pen right to the bitmap, in pixels.
  std::int16_t top = 0;   // The distance from the baseline up to the bitmap's top, in pixels.
};

// The result of measuring or drawing a letter.
enum class LetterStatus : std::uint8_t {
  kOk = 0,
  kNotBegun,  // The caller has not called Begin().
  kBadSize,   // The face has 0 units per em, or the size is not above 0 and at most kMostSize.
  kDamaged,   // The bytes are not a valid outline.
  kTooLarge,  // The bitmap would be more than 255 pixels wide or high, or too far from the pen.
  kNoMemory,  // `picture` is too small for the letter, or `cells` or `gray` is too small for one row.
};

// Returns the name of a status, for diagnostics: "ok", "not begun", ...
const char* LetterStatusName(LetterStatus status) noexcept;

// Draws a letter from its outline (draw/outline.h), for drop caps, which are
// several times larger than the bitmaps in a fonts image. docs/fonts.md
// (Outlines, for letters larger than text) explains the design.
//
// Call Begin(), and then Step() until it returns false. The bitmap has the
// format and the position of a glyph's bitmap (draw::Glyph), so the same code
// draws both. It covers the outline's bounding box.
//
// The caller provides the memory, which must last as long as the painter.
// CellsFor() and GrayFor() return how much the painter needs to fill a number
// of rows at once. With fewer rows, the painter takes more steps, and draws the
// same pixels. Each step reads the outline once, and fills at most
// kMostStripRows rows.
//
// Used by one task.
class LetterPainter {
 public:
  // The most rows that one step fills.
  static constexpr std::size_t kMostStripRows = 16;
  // The largest size, in pixels per em.
  static constexpr Fixed kMostSize = 1024 * kFixedOne;

  // These return how many cells and bytes of gray the painter needs to fill
  // `rows` rows at once of a letter `width` pixels wide.
  static constexpr std::size_t CellsFor(std::size_t width, std::size_t rows) noexcept {
    return Filler::CellsFor(width, rows);
  }
  static constexpr std::size_t GrayFor(std::size_t width, std::size_t rows) noexcept { return width * rows; }

  // Measures `glyph`, of a face with `units` units per em, at `size` pixels per
  // em. Reads the outline once.
  [[nodiscard]] static std::expected<LetterMeasures, LetterStatus> Measure(const OutlineGlyph& glyph,
                                                                           std::uint16_t units, Fixed size) noexcept;

  // Returns the height of a face's capitals at `size`, in 64ths of a pixel.
  static std::uint32_t CapitalsAt(const OutlineFace& face, Fixed size) noexcept;
  // Returns the size at which a face's capitals are `height` 64ths of a pixel
  // high, but at most kMostSize. Returns 0 if the face has no cap height.
  static Fixed SizeForCapitals(const OutlineFace& face, std::uint32_t height) noexcept;

  // `cells` and `gray` are working memory for the filler (draw/fill.h).
  LetterPainter(std::span<std::int16_t> cells, std::span<std::uint8_t> gray) noexcept;

  // Begins to draw `glyph` at `size` into `picture`, which needs PictureBytes()
  // bytes for the letter's width and height. Clears those bytes. `picture` and
  // the glyph's outline must last until the last step.
  [[nodiscard]] LetterStatus Begin(const OutlineGlyph& glyph, std::uint16_t units, Fixed size,
                                   std::span<std::uint8_t> picture) noexcept;
  // Fills the next rows. Returns true if there is more to do, and false if the
  // bitmap is complete or the outline is invalid (Status()).
  [[nodiscard]] bool Step() noexcept;
  LetterStatus Status() const noexcept { return status_; }

  // The measurements of the current letter.
  const LetterMeasures& Measures() const noexcept { return measures_; }
  // The number of rows that Step() fills at once.
  std::size_t StripRows() const noexcept { return stripRows_; }
  // The work on the current letter so far: the lines passed to the filler, the
  // cells that the filler added to, and the pixels that it examined.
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
  std::size_t row_ = 0;  // The next row to fill.
  bool drawing_ = false;
  std::uint32_t lines_ = 0;
  std::uint32_t cellsTouched_ = 0;
  std::uint32_t pixelsVisited_ = 0;
};

}  // namespace bn::draw
