#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

// The text that stands before an item of a list: of a block whose record
// says it has a marker (epub::kBlockMarker), as CSS's predefined counter
// styles write it (CSS Counter Styles Level 3):
//
//   disc, circle, square   U+2022, U+25E6 and U+25AA, whatever the number;
//   decimal                the number in figures;
//   decimal-leading-zero   the same, of two figures at the least;
//   lower-alpha,           the number in letters from 1: a to z, and then
//   upper-alpha            aa, ab and on, each place counted from a as one;
//   lower-roman,           the number in roman numerals, from 1 to 3999,
//   upper-roman            small or capital;
//
// and in figures where its style has no way to write a number: 0 in letters
// or in roman numerals, and 4000 or more in roman numerals. A number is
// followed by a full stop. The space after that, and after a disc, a circle
// or a square, is the reader's to make (layout/face_setting.h, Marker()). A
// record whose marker is none, or is a number that is no marker, has no
// text.
//
// The text is kMostMarkerBytes at the most: the largest number there is,
// 4294967295, is ten figures, and seven letters. A call's work goes with
// how long the text is.

namespace bn::layout {

// The most bytes a marker's text is.
inline constexpr std::size_t kMostMarkerBytes = 16;

// The text of the marker `marker` (an epub::StyleMarker, as its number) of
// the item numbered `number`, made in `room`: empty for none.
std::string_view MarkerText(std::uint8_t marker, std::uint32_t number, std::span<char, kMostMarkerBytes> room) noexcept;

}  // namespace bn::layout
