#pragma once

#include <array>
#include <cstdint>
#include <string_view>

// What Unicode says of how a letter and the marks after it compose, as
// canonical composition has it (Unicode Standard Annex #15): each
// character's canonical combining class, and what two characters compose
// to. The tables are made as part of the build from the Unicode Character
// Database of the version Version() names (third_party/unicode/
// CMakeLists.txt), and compiled in as constant data: on the device they
// stay in flash and are read there.
//
// Every character below U+0300 has the class 0 and composes with nothing
// before it, so that text of those is looked at no further than its
// numbers (MayCompose()).

namespace bn::unicode {

// The version of Unicode the tables are of, such as "17.0.0".
std::string_view Version() noexcept;

// A character's canonical combining class: 0 for a starter, which is most
// characters, and otherwise the class its marks are put in order by.
std::uint8_t CombiningClass(std::uint32_t character) noexcept;

// What `first` and `second` compose to, the one being a starter and the
// other a character that follows it: the primary composite whose canonical
// decomposition they are, a Hangul syllable by Unicode's rule for those, or
// 0 where they compose to nothing.
std::uint32_t Composed(std::uint32_t first, std::uint32_t second) noexcept;

// One bit for each run of 32 characters up to U+FFFF, the lowest bit of the
// first byte for U+0000 to U+001F: whether any of them has a combining
// class or composes with a starter before it.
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
// combining class or by composing with a starter before it. It might where
// this says so, and never where it does not: one bit looked at for a
// character up to U+FFFF.
inline bool MayCompose(std::uint32_t character) noexcept {
  if (character < 0x300) {
    return false;
  }
  if (character <= 0xFFFF) {
    return RunMayCompose(character >> 5U);
  }
  return MayComposeAbove(character);
}

// Which characters of ASCII begin a composition, a bit each, the lowest
// bit of the first byte for U+0000; and one bit for each run of 32
// characters up to U+FFFF, as kComposingRuns has them: whether any of them
// does.
extern const std::array<std::uint8_t, 16> kAsciiFirsts;
extern const std::array<std::uint8_t, 256> kFirstRuns;

// Whether a character might begin a composition, Composed() of it and of
// something after it giving a character. It might where this says so, and
// never where it does not: exactly for ASCII, where a space, a full stop
// or a digit begins none and most letters do; by its run of 32 up to
// U+FFFF; and always above that.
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
