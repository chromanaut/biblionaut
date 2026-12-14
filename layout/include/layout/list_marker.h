#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

// The text that stands before an item of a list, for a block whose record
// records that it has a marker (epub::kBlockMarker), as CSS's predefined
// counter styles write it (CSS Counter Styles Level 3):
//
//   disc, circle, square   U+2022, U+25E6 and U+25AA, whatever the number;
//   decimal                the number in figures;
//   decimal-leading-zero   the same, with at least two figures;
//   lower-alpha,           the number in letters from 1: a to z, and then
//   upper-alpha            aa, ab and so on, each place counted from a as one;
//   lower-roman,           the number in roman numerals, from 1 to 3999,
//   upper-roman            lowercase or uppercase;
//
// and in figures where its style has no way to write a number: 0 in letters
// or in roman numerals, and 4000 or more in roman numerals. A period follows
// a number. The text has no space after the period, or after a disc, a
// circle or a square: the face setting places the marker one space away
// from the item's text (layout/face_setting.h, Markers()). A record whose
// marker is none, or is a number that is not a marker, has no text.
//
// The text is at most kMostMarkerBytes long: the largest number,
// 4294967295, is ten figures, and seven letters. A call's work is
// proportional to the length of the text.

namespace bn::layout {

// The most bytes a marker's text can have.
inline constexpr std::size_t kMostMarkerBytes = 16;

// The text of the marker `marker` (an epub::StyleMarker, as its number) of
// the item numbered `number`, written into `room`: empty for none.
std::string_view MarkerText(std::uint8_t marker, std::uint32_t number, std::span<char, kMostMarkerBytes> room) noexcept;

}  // namespace bn::layout
