#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include "core/display.h"

namespace bn::ui {

// A rectangle of a page, in the page's pixels. `right` and `bottom` are past
// the end.
struct PageRect {
  std::int32_t left = 0;
  std::int32_t top = 0;
  std::int32_t right = 0;
  std::int32_t bottom = 0;
};

// Draws one band of a page, and converts it to the panel's format.
//
// The band holds two bits of ink for each pixel, from 0 for paper to 3 for
// black, in the page's orientation. A 32-bit word holds 16 pixels of a row, so
// one word operation draws up to 16 pixels. Levels() and Bits() then turn the
// pixels to the panel's orientation. docs/glyph-panel.md (Drawing a band)
// explains the design.
//
// If two things overlap, the band keeps the darker ink. Each function draws
// only the part that is inside the band.
class InkBand {
 public:
  // Returns the number of words that a band of `width` by `height` pixels
  // needs.
  static constexpr std::size_t WordsFor(std::uint32_t width, std::uint32_t height) noexcept {
    return std::size_t{RowWords(width)} * Rows(height);
  }

  // Starts a blank band that covers `area` of the page. `memory` must have at
  // least WordsFor() words, and must outlive this object. `turn` is the
  // panel's (core::Display::ReadingTurn()).
  InkBand(std::span<std::uint32_t> memory, const PageRect& area, core::PanelTurn turn) noexcept;

  // Returns whether any of `rect` is inside the band.
  bool Reaches(const PageRect& rect) const noexcept {
    return rect.left < area_.right && rect.right > area_.left && rect.top < area_.bottom && rect.bottom > area_.top;
  }

  // Draws a bitmap that fills `rect`. It has the format of a glyph's bitmap,
  // and at least draw::PictureBytes() bytes.
  void DrawBitmap(std::span<const std::uint8_t> bitmap, const PageRect& rect) noexcept;
  // Draws a row of pixels from (left, y) on. Each byte holds the ink of one
  // pixel in its low two bits.
  void DrawRow(std::span<const std::uint8_t> ink, std::int32_t left, std::int32_t y) noexcept;
  // Fills `rect` with `ink`, a level from 0 to 3.
  void Fill(const PageRect& rect, std::uint32_t ink) noexcept;
  // Inverts the ink in `rect`: ink i becomes 3 - i.
  void Invert(const PageRect& rect) noexcept;

  // Returns whether any pixel is gray: neither paper nor black.
  bool HasGray() const noexcept;
  // These write the band in the panel's orientation: Levels() as
  // core::PanelPicture::Strip() returns it, and Bits() as
  // core::PanelPicture::WriteBits() writes it for one plane. `out` must have
  // the size of the strip.
  void Levels(std::span<std::uint8_t> out) const noexcept;
  void Bits(core::PlaneRule rule, std::span<std::uint8_t> out) const noexcept;

 private:
  // The part of a shape in one column of words.
  struct Column {
    std::uint32_t* word = nullptr;  // The word of its first row.
    std::uint32_t rows = 0;
    std::uint32_t first = 0;  // The position of its first pixel in the word, from 0 to 15.
    std::uint32_t count = 0;  // Its width in pixels.
    std::int32_t x = 0;       // Its top left corner on the page.
    std::int32_t y = 0;
  };

  static constexpr std::uint32_t kWordPixels = 16;
  // Bits() converts this many rows at a time.
  static constexpr std::uint32_t kRowGroup = 8;
  static constexpr std::uint32_t RowWords(std::uint32_t width) noexcept {
    return (width + kWordPixels - 1) / kWordPixels;
  }
  static constexpr std::uint32_t Rows(std::uint32_t height) noexcept {
    return (height + kRowGroup - 1) / kRowGroup * kRowGroup;
  }

  // Calls `draw` with each column of words that holds a part of `rect`.
  template <typename Draw>
  void ForEachColumn(const PageRect& rect, Draw draw) noexcept;
  // Writes the band for a panel that is turned a quarter. Each byte of `out`
  // holds the pixels of `byteRows` rows of the page, and `blank` is such a byte
  // of paper. `gather` converts that many rows of one column of words, and
  // returns false if they are all paper.
  template <typename Gather>
  void TurnAQuarter(std::span<std::uint8_t> out, std::uint32_t byteRows, std::uint8_t blank,
                    Gather gather) const noexcept;
  // Writes the band for a panel that is not turned, or is upside down.
  // `convert` returns the pixels of one word in the top `wordBytes` bytes of its
  // result.
  template <typename Convert>
  void WriteRows(std::span<std::uint8_t> out, std::uint32_t wordBytes, Convert convert) const noexcept;

  PageRect area_;
  core::PanelTurn turn_;
  std::uint32_t rowWords_;
  std::uint32_t rows_;
  // The page's coordinates of the first pixel in the memory. The memory can
  // begin before the area (InkBand()).
  std::int32_t left_;
  std::int32_t top_;
  std::span<std::uint32_t> words_;
};

}  // namespace bn::ui
