#pragma once

#include <array>
#include <cstdint>
#include <string_view>

// Unicode's data for canonical composition (Unicode Standard Annex #15), which
// combines a letter and the marks after it into one character: each
// character's canonical combining class, the result for each pair of characters
// that composes, and which characters are combining marks. The build makes the
// tables (third_party/unicode/CMakeLists.txt). They are constant data, which
// stays in flash on a device. docs/mark-composer.md describes them.

namespace bn::unicode {

// Returns the version of Unicode that the tables are from, such as "17.0.0".
std::string_view Version() noexcept;

// Returns a character's canonical combining class. Most characters are
// starters, whose class is 0. Canonical ordering sorts a run of marks by their
// classes.
std::uint8_t CombiningClass(std::uint32_t character) noexcept;

// Returns whether a character is a combining mark: its general category is Mn,
// Mc, or Me. Some marks have the combining class 0, such as some vowel signs of
// Thai. For a character from U+0300 on, this costs a binary search.
bool IsCombiningMark(std::uint32_t character) noexcept;

// Returns the character that `first`, a starter, and `second`, a later
// character, compose to, or 0 if they do not compose. The result is the
// primary composite whose canonical decomposition they are, or a Hangul
// syllable.
std::uint32_t Composed(std::uint32_t first, std::uint32_t second) noexcept;

// One bit for each run of 32 characters up to U+FFFF. The lowest bit of the
// first byte is for U+0000 to U+001F. A run's bit is set if any of its
// characters has a combining class or composes with an earlier starter.
extern const std::array<std::uint8_t, 256> kComposingRuns;

// Returns the bit of a run of 32 characters in kComposingRuns. `run` is a code
// point up to U+FFFF, shifted right by five bits.
inline bool RunMayCompose(std::uint32_t run) noexcept {
  return ((std::uint32_t{kComposingRuns[run >> 3U]} >> (run & 7U)) & 1U) != 0;
}

// MayCompose() for a character above U+FFFF.
bool MayComposeAbove(std::uint32_t character) noexcept;

// Returns whether a character may have a combining class or compose with an
// earlier starter. If this returns false, the character does neither. Up to
// U+FFFF, the answer applies to the character's whole run of 32. No character
// below U+0300 does either, so those need no lookup.
inline bool MayCompose(std::uint32_t character) noexcept {
  if (character < 0x300) {
    return false;
  }
  if (character <= 0xFFFF) {
    return RunMayCompose(character >> 5U);
  }
  return MayComposeAbove(character);
}

// kAsciiFirsts has one bit for each ASCII character: whether the character
// begins a composition. The lowest bit of the first byte is for U+0000.
// kFirstRuns has one bit for each run of 32 characters up to U+FFFF, in the
// order of kComposingRuns: whether any character of the run begins a
// composition.
extern const std::array<std::uint8_t, 16> kAsciiFirsts;
extern const std::array<std::uint8_t, 256> kFirstRuns;

// Returns whether a character may begin a composition, which means that
// Composed() returns a character for it and some later character. If this
// returns false, the character begins no composition. The answer is exact for
// ASCII, where most letters begin a composition, and a space, a period, or a
// digit does not. From U+0080 to U+FFFF, the answer applies to the character's
// whole run of 32. Above U+FFFF, it is always true.
inline bool MayBeginComposition(std::uint32_t character) noexcept {
  if (character < 0x80) {
    return ((std::uint32_t{kAsciiFirsts[character >> 3U]} >> (character & 7U)) & 1U) != 0;
  }
  if (character <= 0xFFFF) {
    return ((std::uint32_t{kFirstRuns[character >> 8U]} >> ((character >> 5U) & 7U)) & 1U) != 0;
  }
  return true;
}

}  // namespace bn::unicode
