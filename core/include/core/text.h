#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

// Text a byte at a time: ASCII's classes of characters and its case,
// hexadecimal digits, white space, the parts of a text, and text seen as bytes
// and bytes seen as text. Each function that changes or sorts characters
// leaves every byte beyond ASCII as it is, so it leaves the characters of UTF-8
// text beyond ASCII whole. Those that take a part of a text count bytes, so
// they can split such a character.

namespace bn::core {

// Whether `ch` is an ASCII digit, capital letter, small letter, or letter.
constexpr bool IsAsciiDigit(char ch) noexcept { return ch >= '0' && ch <= '9'; }
constexpr bool IsAsciiCapital(char ch) noexcept { return ch >= 'A' && ch <= 'Z'; }
constexpr bool IsAsciiSmall(char ch) noexcept { return ch >= 'a' && ch <= 'z'; }
constexpr bool IsAsciiLetter(char ch) noexcept { return IsAsciiCapital(ch) || IsAsciiSmall(ch); }

// `ch`, small where it is an ASCII capital letter.
constexpr char AsciiLower(char ch) noexcept { return IsAsciiCapital(ch) ? static_cast<char>(ch - 'A' + 'a') : ch; }

// The value of `ch` as a hexadecimal digit of either case, or -1 where it is
// not one.
constexpr int AsciiHexValue(char ch) noexcept {
  if (IsAsciiDigit(ch)) {
    return ch - '0';
  }
  const char small = AsciiLower(ch);
  return small >= 'a' && small <= 'f' ? small - 'a' + 10 : -1;
}
constexpr bool IsAsciiHexDigit(char ch) noexcept { return AsciiHexValue(ch) >= 0; }

// Whether `a` and `b` are the same text but for the case of ASCII letters.
constexpr bool SameButForCase(std::string_view a, std::string_view b) noexcept {
  return a.size() == b.size() &&
         std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) { return AsciiLower(x) == AsciiLower(y); });
}

// Whether `text` ends with `ending`, but for the case of ASCII letters.
constexpr bool EndsWithButForCase(std::string_view text, std::string_view ending) noexcept {
  return text.size() >= ending.size() && SameButForCase(text.substr(text.size() - ending.size()), ending);
}

// Whether `ch` is white space as HTML, CSS and SVG count it, ASCII's white
// space: a space, a tab, a line feed, a carriage return or a form feed.
constexpr bool IsAsciiSpace(char ch) noexcept {
  return ch == ' ' || ch == '\t' || ch == '\n' || ch == '\r' || ch == '\f';
}
// Whether `ch` is white space as XML counts it: the same, but for the form
// feed.
constexpr bool IsXmlSpace(char ch) noexcept { return ch == ' ' || ch == '\t' || ch == '\n' || ch == '\r'; }

// `text` without the ASCII white space at either end.
constexpr std::string_view TrimAsciiSpace(std::string_view text) noexcept {
  while (!text.empty() && IsAsciiSpace(text.front())) {
    text.remove_prefix(1);
  }
  while (!text.empty() && IsAsciiSpace(text.back())) {
    text.remove_suffix(1);
  }
  return text;
}

// The bytes of `text` from `from` up to `end`, which the caller has checked
// lie inside it: unlike substr(), it cannot throw.
constexpr std::string_view Part(std::string_view text, std::size_t from, std::size_t end) noexcept {
  return {text.data() + from, end - from};
}

// The first `count` bytes of `text`, or all of it where it is no longer than
// that, and what follows them, or an empty view.
constexpr std::string_view First(std::string_view text, std::size_t count) noexcept {
  text.remove_suffix(text.size() - std::min(count, text.size()));
  return text;
}
constexpr std::string_view After(std::string_view text, std::size_t count) noexcept {
  text.remove_prefix(std::min(count, text.size()));
  return text;
}

// The bytes that hold `text`, and the text that `bytes` hold.
inline std::span<const std::uint8_t> BytesOf(std::string_view text) noexcept {
  // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): characters as the bytes they are.
  return {reinterpret_cast<const std::uint8_t*>(text.data()), text.size()};
}
inline std::string_view TextOf(std::span<const std::uint8_t> bytes) noexcept {
  // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): bytes as the characters they are.
  return {reinterpret_cast<const char*>(bytes.data()), bytes.size()};
}

}  // namespace bn::core
