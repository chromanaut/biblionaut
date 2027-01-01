#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace bn::layout {

// The longest marker text, in bytes: 3888 in roman numerals, and a period.
inline constexpr std::size_t kMostMarkerBytes = 16;

// Writes the text of a list item's marker into `room`, and returns it.
// `marker` is the number of an epub::StyleMarker, and `number` is the item's
// number. The text follows CSS's predefined counter styles (CSS Counter Styles
// Level 3), as docs/face-setting.md describes:
//
//   disc, circle, square        U+2022, U+25E6, or U+25AA
//   decimal                     the number in digits
//   decimal-leading-zero        the same, with at least two digits
//   lower-alpha, upper-alpha    a to z, then aa, ab, and so on
//   lower-roman, upper-roman    roman numerals
//
// A period follows digits, letters, and roman numerals. The text is in digits
// for a number that the style cannot write: 0 in letters, and 0 or more than
// 3999 in roman numerals. The text has no space at its end, because the face
// setting adds the space between a marker and the item's text
// (FaceSetting::Markers()). The text is empty for StyleMarker::kNone, and for a
// number that is not a StyleMarker.
std::string_view MarkerText(std::uint8_t marker, std::uint32_t number, std::span<char, kMostMarkerBytes> room) noexcept;

}  // namespace bn::layout
