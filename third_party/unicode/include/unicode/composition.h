#pragma once

#include <array>
#include <cstdint>
#include <string_view>

// Unicode's rules for how a letter composes with the marks after it, as
// canonical composition defines them (Unicode Standard Annex #15): each
// character's canonical combining class, and what two characters compose
// to. The build makes the tables from the Unicode Character Database of the
// version that Version() names (third_party/unicode/CMakeLists.txt) and
// compiles them in as constant data: on the device they stay in flash, and
// the code reads them there.
//
// Every character below U+0300 has the class 0 and composes with nothing
// before it, so MayCompose() rejects such a character by its number alone.

namespace bn::unicode {

// The version of Unicode the tables are of, such as "17.0.0".
std::string_view Version() noexcept;

// A character's canonical combining class: 0 for a starter, which most
// characters are, and otherwise the class by which canonical ordering sorts
// a run of marks.
std::uint8_t CombiningClass(std::uint32_t character) noexcept;

// What `first`, a starter, and `second`, a character that follows it,
// compose to: the primary composite whose canonical decomposition they are,
// a Hangul syllable by Unicode's rule for those, or 0 if they compose to
// nothing.
std::uint32_t Composed(std::uint32_t first, std::uint32_t second) noexcept;

// One bit for each run of 32 characters up to U+FFFF, with the lowest bit
// of the first byte for U+0000 to U+001F. A run's bit is set if any of its
// characters has a combining class or composes with a starter before it.
extern const std::array<std::uint8_t, 256> kComposingRuns;

// Whether any character of a run of 32 up to U+FFFF has a combining class
// or composes with a starter before it: `run` is a character's number
// shifted right five places.
inline bool RunMayCompose(std::uint32_t run) noexcept {
  return ((std::uint32_t{kComposingRuns[run >> 3U]} >> (run & 7U)) & 1U) != 0;
}

// MayCompose() of a character above U+FFFF.
bool MayComposeAbove(std::uint32_t character) noexcept;

// Whether a character might change anything in composition, by having a
// combining class or by composing with a starter before it. When this
// returns false, the character changes nothing; when it returns true, the
// character might. For a character up to U+FFFF, it reads one bit.
inline bool MayCompose(std::uint32_t character) noexcept {
  if (character < 0x300) {
    return false;
  }
  if (character <= 0xFFFF) {
    return RunMayCompose(character >> 5U);
  }
  return MayComposeAbove(character);
}

// kAsciiFirsts has one bit for each ASCII character, with the lowest bit of
// the first byte for U+0000: whether that character begins a composition.
// kFirstRuns has one bit for each run of 32 characters up to U+FFFF, laid
// out as in kComposingRuns: whether any character of the run begins one.
extern const std::array<std::uint8_t, 16> kAsciiFirsts;
extern const std::array<std::uint8_t, 256> kFirstRuns;

// Whether a character might begin a composition, that is, whether Composed()
// of it and a character after it might return a character. When this
// returns false, the character begins none; when it returns true, it might.
// The answer is exact for ASCII, where a space, a period or a digit begins
// none and most letters do. Up to U+FFFF, the answer goes by the
// character's run of 32, and above that it is always true.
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
