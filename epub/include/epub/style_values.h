#pragma once

#include <cstddef>
#include <cstdint>
#include <utility>

// The style values that have one representation wherever they appear: in
// the style that StyleStack computes for an element (epub/style_stack.h),
// in the style that DocumentBlocks computes for a block, and in a chapter's
// segment, for a block and for a run of text (epub/segment.h). The
// importer passes them from one to the next unchanged.

namespace bn::epub {

// A length as the sum of three amounts, so that lengths in ems, in pixels
// and in percentages can be added together, and nothing stored depends on
// the reader's font or on the page. Each amount is clamped to the range of
// 16 bits.
struct StyleLength {
  std::int16_t em = 0;       // 64ths of the reader's text size.
  std::int16_t px = 0;       // 8ths of a CSS pixel.
  std::int16_t percent = 0;  // 64ths of a hundredth of the page's text width.

  bool IsZero() const noexcept { return em == 0 && px == 0 && percent == 0; }
  friend bool operator==(const StyleLength&, const StyleLength&) = default;
};

// How a block's lines are aligned between its sides.
enum class StyleAlign : std::uint8_t { kUnset, kLeft, kRight, kCenter, kJustify, kStart, kEnd };

// The number that a block's record in a segment stores for it
// (BlockStyle::align): 0 left, 1 right, 2 center, 3 justified, 4 start,
// 5 end. AlignNumber() maps kUnset, an alignment that nothing declared, to
// start, the side that lines start from.
inline constexpr std::uint8_t kMostAlignNumber = 5;
constexpr std::uint8_t AlignNumber(StyleAlign align) noexcept {
  const StyleAlign said = align == StyleAlign::kUnset ? StyleAlign::kStart : align;
  return static_cast<std::uint8_t>(unsigned{std::to_underlying(said)} - 1U);
}
// Segments on a card store these numbers, so they never change.
static_assert(AlignNumber(StyleAlign::kLeft) == 0 && AlignNumber(StyleAlign::kRight) == 1 &&
              AlignNumber(StyleAlign::kCenter) == 2 && AlignNumber(StyleAlign::kJustify) == 3 &&
              AlignNumber(StyleAlign::kStart) == 4 && AlignNumber(StyleAlign::kEnd) == kMostAlignNumber &&
              AlignNumber(StyleAlign::kUnset) == 4);

// The marker before an item of a list. A block's record in a segment
// stores the number (BlockStyle::marker), so a new marker goes at the end,
// and no marker ever gets another number.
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

// The most markers of outer items that a block's record holds. A block that
// is the first block of an item can also be the first block of the items
// around that item, as in a list nested directly in an item, and then it
// carries their markers too. A segment stores at most this many, so a change
// to it is a change to the format.
inline constexpr std::size_t kMostOuterMarkers = 3;

// The text style as bits: of TextStyle::bits, and of RunStyle::bits, which
// a segment's style item stores exactly as they are defined here.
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
