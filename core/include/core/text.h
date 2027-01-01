#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

// Functions for text as bytes: ASCII character classes and case, hexadecimal
// digits, white space, and parts of a text.
//
// They leave bytes beyond ASCII unchanged, so they are safe for UTF-8. The
// functions that return a part of a text count bytes, and can split a
// character.
//
// text.cpp defines the functions that loop, so that the compiler does not copy
// each loop into its callers.

namespace bn::core {

// Return whether `ch` is an ASCII digit, a capital letter, a small letter, or a
// letter in either case.
constexpr bool IsAsciiDigit(char ch) noexcept { return ch >= '0' && ch <= '9'; }
constexpr bool IsAsciiCapital(char ch) noexcept { return ch >= 'A' && ch <= 'Z'; }
constexpr bool IsAsciiSmall(char ch) noexcept { return ch >= 'a' && ch <= 'z'; }
constexpr bool IsAsciiLetter(char ch) noexcept { return IsAsciiCapital(ch) || IsAsciiSmall(ch); }

// Returns `ch` in lower case if it is an ASCII capital letter, and otherwise
// unchanged.
constexpr char AsciiLower(char ch) noexcept { return IsAsciiCapital(ch) ? static_cast<char>(ch - 'A' + 'a') : ch; }

// Returns the value of `ch` as a hexadecimal digit in either case, or -1 if it
// is not one.
constexpr int AsciiHexValue(char ch) noexcept {
  if (IsAsciiDigit(ch)) {
    return ch - '0';
  }
  const char small = AsciiLower(ch);
  return small >= 'a' && small <= 'f' ? small - 'a' + 10 : -1;
}
constexpr bool IsAsciiHexDigit(char ch) noexcept { return AsciiHexValue(ch) >= 0; }

// Returns whether the `count` bytes at `a` and at `b` are equal, apart from the
// case of ASCII letters. It takes two pointers and one count because two views
// would make every call larger, by about 3 KB of flash in total in the T5's
// book viewer.
bool SameBytesButForCase(const char* a, const char* b, std::size_t count) noexcept;

// Returns whether `a` and `b` are equal, apart from the case of ASCII letters.
// It compares the lengths inline, so texts of different lengths cost no call.
inline bool SameButForCase(std::string_view a, std::string_view b) noexcept {
  // NOLINTNEXTLINE(bugprone-suspicious-stringview-data-usage): `b` is as long as `a`, whose length the call passes.
  return a.size() == b.size() && SameBytesButForCase(a.data(), b.data(), a.size());
}

// Returns whether `text` ends with `ending`, apart from the case of ASCII
// letters.
inline bool EndsWithButForCase(std::string_view text, std::string_view ending) noexcept {
  return text.size() >= ending.size() && SameButForCase(text.substr(text.size() - ending.size()), ending);
}

// Returns whether `ch` is white space in HTML, CSS, and SVG: a space, a tab, a
// line feed, a carriage return, or a form feed.
constexpr bool IsAsciiSpace(char ch) noexcept {
  return ch == ' ' || ch == '\t' || ch == '\n' || ch == '\r' || ch == '\f';
}
// Returns whether `ch` is white space in XML, which does not include the form
// feed.
constexpr bool IsXmlSpace(char ch) noexcept { return ch == ' ' || ch == '\t' || ch == '\n' || ch == '\r'; }

// Returns `text` without the ASCII white space at either end.
std::string_view TrimAsciiSpace(std::string_view text) noexcept;

// Returns the 64-bit FNV-1a hash of `text`. `anyCase` hashes ASCII capitals as
// lowercase letters. Files on the card store values derived from this hash. If
// you change the algorithm, raise the versions of those files.
std::uint64_t TextHash(std::string_view text, bool anyCase = false) noexcept;

// Returns the bytes of `text` from `from` up to, but not including, `end`. The
// caller must check that both are inside the text. Unlike substr(), this cannot
// throw.
constexpr std::string_view Part(std::string_view text, std::size_t from, std::size_t end) noexcept {
  return {text.data() + from, end - from};
}

// First() returns the first `count` bytes of `text`, or all of it if it is
// shorter. After() returns the bytes that follow them, or an empty view.
constexpr std::string_view First(std::string_view text, std::size_t count) noexcept {
  text.remove_suffix(text.size() - std::min(count, text.size()));
  return text;
}
constexpr std::string_view After(std::string_view text, std::size_t count) noexcept {
  text.remove_prefix(std::min(count, text.size()));
  return text;
}

// Convert between text and the bytes that hold it, without copying.
inline std::span<const std::uint8_t> BytesOf(std::string_view text) noexcept {
  // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): characters as the bytes they are.
  return {reinterpret_cast<const std::uint8_t*>(text.data()), text.size()};
}
inline std::string_view TextOf(std::span<const std::uint8_t> bytes) noexcept {
  // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): bytes as the characters they are.
  return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
}

}  // namespace bn::core
