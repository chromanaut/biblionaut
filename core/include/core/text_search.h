#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

// Searches a text for a part in time proportional to the text's length, even
// for a text and a part that make a simple search slow.
//
// A simple search tries every position in the text, and can compare the whole
// part at each one. It does so, for example, if the text is a run of a's and
// the part is a shorter run of a's with a b at its end. A book can contain
// both, and would then cost a million comparisons for a text of 2 KB.
//
// ContainsText() uses Crochemore and Perrin's two-way method ("Two-way
// string-matching", Journal of the ACM 38(3), 1991), which needs memory for
// only a few numbers.

namespace bn::core {

// The most pairs of bytes that ContainsText() compares for each byte of the
// text.
inline constexpr std::size_t kMostComparedPerByte = 6;

// Returns whether `part` occurs in `text`. If `anyCase`, the case of ASCII
// letters does not matter. An empty part occurs in every text. Adds to
// `compared` the number of pairs of bytes that it compared, at most
// kMostComparedPerByte for each byte of `text`.
bool ContainsText(std::string_view text, std::string_view part, bool anyCase, std::uint64_t& compared) noexcept;

}  // namespace bn::core
