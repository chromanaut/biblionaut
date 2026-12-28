#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

// UTF-8: reading it a character at a time, strictly; finding where its
// characters begin; and writing a character.

namespace bn::core {

// The largest code point there is.
inline constexpr std::uint32_t kLargestCodePoint = 0x10FFFF;

// Whether `codePoint` is a Unicode scalar value, which is a code point that
// text can hold: at most kLargestCodePoint, and not one of the surrogates,
// which UTF-16 reserves to write the larger code points in two parts.
constexpr bool IsScalarValue(std::uint32_t codePoint) noexcept {
  return codePoint <= kLargestCodePoint && (codePoint < 0xD800 || codePoint > 0xDFFF);
}

// The replacement character, U+FFFD, which stands for one that cannot be read
// or written.
inline constexpr std::uint32_t kReplacementCharacter = 0xFFFD;

// One character of some text.
struct Character {
  std::uint32_t codePoint = 0;
  std::size_t bytes = 1;
  bool good = false;  // A valid character. If false, one byte that does not begin a valid character.
};

// Decodes the character that begins at `text[at]`, which must be inside
// `text`. Decoding is strict: it rejects overlong encodings, surrogates
// (half of a UTF-16 pair), and anything past the last code point. A byte
// that does not begin a character that passes these checks comes back as
// one invalid byte, and decoding continues at the byte after it.
constexpr Character CharacterAt(std::string_view text, std::size_t at) noexcept {
  const auto lead = static_cast<std::uint8_t>(text[at]);
  if (lead < 0x80) {
    return {.codePoint = lead, .bytes = 1, .good = true};
  }
  std::size_t length = 0;
  std::uint32_t value = 0;
  std::uint32_t least = 0;
  if (lead >= 0xC2 && lead <= 0xDF) {
    length = 2;
    value = lead & 0x1FU;
    least = 0x80;
  } else if (lead >= 0xE0 && lead <= 0xEF) {
    length = 3;
    value = lead & 0x0FU;
    least = 0x800;
  } else if (lead >= 0xF0 && lead <= 0xF4) {
    length = 4;
    value = lead & 0x07U;
    least = 0x10000;
  } else {
    return {};
  }
  if (text.size() - at < length) {
    return {};
  }
  for (std::size_t i = 1; i < length; ++i) {
    const auto next = static_cast<std::uint8_t>(text[at + i]);
    if ((next & 0xC0U) != 0x80U) {
      return {};
    }
    value = (value << 6U) | (next & 0x3FU);
  }
  if (value < least || !IsScalarValue(value)) {
    return {};
  }
  return {.codePoint = value, .bytes = length, .good = true};
}

// Whether `byte` continues a character rather than beginning one: each byte
// of a character after its first has the form 10xxxxxx.
constexpr bool ContinuesCharacter(std::uint8_t byte) noexcept { return (byte & 0xC0U) == 0x80U; }
constexpr bool ContinuesCharacter(char byte) noexcept { return ContinuesCharacter(static_cast<std::uint8_t>(byte)); }

// How many bytes the character that begins with `first` has, as that byte
// says: 1 for ASCII, and for a byte that begins no character. It reads no
// further, so it suits text whose characters are known to be whole; for any
// other text, CharacterAt() checks each one.
constexpr std::size_t CharacterBytes(char first) noexcept {
  const auto byte = static_cast<std::uint8_t>(first);
  if (byte >= 0xF0U) {
    return 4;
  }
  if (byte >= 0xE0U) {
    return 3;
  }
  if (byte >= 0xC0U) {
    return 2;
  }
  return 1;
}

// How many bytes from the start of `text` a cut after at most `most` bytes
// keeps: all of them where `text` is no longer than `most`, and otherwise
// `most`, moved back to the start of the character that the cut would split.
constexpr std::size_t WholeCharacterBytes(std::string_view text, std::size_t most) noexcept {
  if (most >= text.size()) {
    return text.size();
  }
  while (most > 0 && ContinuesCharacter(text[most])) {
    --most;
  }
  return most;
}

// The most bytes that a character takes.
inline constexpr std::size_t kMostCharacterBytes = 4;

// Writes `codePoint`, which must be at most kLargestCodePoint, as UTF-8 at the
// start of `out`, and returns how many bytes it wrote. It writes a surrogate
// as it would any other code point, so a caller that may have one replaces it
// first.
constexpr std::size_t EncodeCharacter(std::uint32_t codePoint, std::span<char, kMostCharacterBytes> out) noexcept {
  const auto byte = [](std::uint32_t value) { return static_cast<char>(static_cast<std::uint8_t>(value)); };
  if (codePoint < 0x80U) {
    out[0] = byte(codePoint);
    return 1;
  }
  if (codePoint < 0x800U) {
    out[0] = byte(0xC0U | (codePoint >> 6U));
    out[1] = byte(0x80U | (codePoint & 0x3FU));
    return 2;
  }
  if (codePoint < 0x10000U) {
    out[0] = byte(0xE0U | (codePoint >> 12U));
    out[1] = byte(0x80U | ((codePoint >> 6U) & 0x3FU));
    out[2] = byte(0x80U | (codePoint & 0x3FU));
    return 3;
  }
  out[0] = byte(0xF0U | (codePoint >> 18U));
  out[1] = byte(0x80U | ((codePoint >> 12U) & 0x3FU));
  out[2] = byte(0x80U | ((codePoint >> 6U) & 0x3FU));
  out[3] = byte(0x80U | (codePoint & 0x3FU));
  return 4;
}

}  // namespace bn::core
