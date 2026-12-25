#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

// Finds one text inside another in time proportional to their length, whatever
// they hold.
//
// The plain way tries the part at every place in the text, and starts again
// one byte further on after each failure. For a text of a's and a part of a's
// that ends in a b, it compares the whole part at every place. Where a book
// chooses both, that is a million comparisons for a text of 2 KB.
//
// ContainsText() uses Crochemore and Perrin's two-way method ("Two-way
// string-matching", Journal of the ACM 38(3), 1991), which needs no memory
// beyond a few numbers.

namespace bn::core {

// The most bytes that ContainsText() compares for each byte of the text.
inline constexpr std::size_t kMostComparedPerByte = 6;

// Whether `part` occurs in `text`, with ASCII letters in any case if `anyCase`.
// An empty part occurs in any text. Adds to `compared` the number of pairs of
// bytes that it compared: at most kMostComparedPerByte for each byte of `text`.
bool ContainsText(std::string_view text, std::string_view part, bool anyCase, std::uint64_t& compared) noexcept;

}  // namespace bn::core
