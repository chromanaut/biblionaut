#pragma once

#include <cstddef>
#include <cstdint>
#include <utility>

// Style values that StyleStack (epub/style_stack.h), DocumentBlocks
// (epub/document_blocks.h), and a chapter's segment (epub/segment.h) share.
// The importer passes them on unchanged, and segments on a card store them, so
// a change to a stored number or bit changes the segment's format.

namespace bn::epub {

// A length as the sum of three amounts. The sum makes it possible to add
// lengths in different units without knowing the reader's text size or the
// page's width. StyleStack clamps each amount to 16 bits.
struct StyleLength {
  std::int16_t em = 0;       // 64ths of the reader's text size.
  std::int16_t px = 0;       // 8ths of a CSS pixel.
  std::int16_t percent = 0;  // 64ths of a hundredth of the page's text width.

  bool IsZero() const noexcept { return em == 0 && px == 0 && percent == 0; }
  friend bool operator==(const StyleLength&, const StyleLength&) = default;
};

// The alignment of a block's lines.
enum class StyleAlign : std::uint8_t { kUnset, kLeft, kRight, kCenter, kJustify, kStart, kEnd };

// Returns the number that a block's record in a segment stores for an alignment
// (BlockStyle::align): 0 left, 1 right, 2 center, 3 justify, 4 start, 5 end.
// The record has no number for kUnset, and stores it as start.
inline constexpr std::uint8_t kMostAlignNumber = 5;
constexpr std::uint8_t AlignNumber(StyleAlign align) noexcept {
  const StyleAlign said = align == StyleAlign::kUnset ? StyleAlign::kStart : align;
  return static_cast<std::uint8_t>(unsigned{std::to_underlying(said)} - 1U);
}
// Never change these numbers, because segments on a card store them.
static_assert(AlignNumber(StyleAlign::kLeft) == 0 && AlignNumber(StyleAlign::kRight) == 1 &&
              AlignNumber(StyleAlign::kCenter) == 2 && AlignNumber(StyleAlign::kJustify) == 3 &&
              AlignNumber(StyleAlign::kStart) == 4 && AlignNumber(StyleAlign::kEnd) == kMostAlignNumber &&
              AlignNumber(StyleAlign::kUnset) == 4);

// The marker before an item of a list. A block's record in a segment stores the
// number (BlockStyle::marker). Add a new marker at the end, and never change a
// number.
enum class StyleMarker : std::uint8_t {
  kNone = 0,
  kDisc = 1,
  kCircle = 2,
  kSquare = 3,
  kDecimal = 4,
  kDecimalLeadingZero = 5,
  kLowerAlpha = 6,
  kUpperAlpha = 7,
  kLowerRoman = 8,
  kUpperRoman = 9,
};

// The most markers of outer items that a block's record holds. If a list begins
// directly inside an item, the first block of the inner item is also the first
// block of the outer item, and has both markers. A change to this limit changes
// the segment's format.
inline constexpr std::size_t kMostOuterMarkers = 3;

// The bits of TextStyle::bits and RunStyle::bits. A segment stores them
// unchanged.
inline constexpr std::uint16_t kTextBold = 1U << 0U;
inline constexpr std::uint16_t kTextItalic = 1U << 1U;
inline constexpr std::uint16_t kTextUnderline = 1U << 2U;
inline constexpr std::uint16_t kTextLineThrough = 1U << 3U;
inline constexpr std::uint16_t kTextSmallCaps = 1U << 4U;
inline constexpr std::uint16_t kTextRaised = 1U << 5U;
inline constexpr std::uint16_t kTextLowered = 1U << 6U;
inline constexpr std::uint16_t kTextOldstyleFigures = 1U << 7U;
inline constexpr std::uint16_t kTextBits = 0xFFU;

}  // namespace bn::epub
