#pragma once

#include <array>
#include <cstdint>

// Unicode's case mappings: what a character becomes in uppercase, in
// lowercase and in titlecase, as Unicode's default case conversion defines
// them (the Unicode Standard, 3.13), with the mappings that hold in every
// language and context. It leaves out the conditional mappings of
// SpecialCasing.txt: the final sigma, which needs the letters around it,
// and the mappings of Lithuanian, Turkish and Azeri. The build makes the
// tables from the Unicode Character Database of the version that Version()
// names (unicode/composition.h) and compiles them in as constant data: on
// the device they stay in flash, and the code reads them there.
//
// A character maps to one character, or to two or three where Unicode's
// full mappings say so, as `ß` becomes `SS` in uppercase and `Ss` in
// titlecase. A character that has no mapping to a case maps to itself.
// A mapping never leaves the character's plane, and the tables rely on
// that (case.cpp checks it as it compiles).
//
// Work: a character below U+0080 costs a comparison or two. Any other
// costs two binary searches: among the 151 mappings to more than one
// character, and among about 200 runs of characters that map alike. A
// titlecase mapping that the titlecase runs leave out costs a third search,
// among the uppercase runs.

namespace bn::unicode {

// The case to which a character is mapped.
enum class Case : std::uint8_t { kUpper, kLower, kTitle };

// What a character maps to: `count` characters, one to three, at the start
// of `characters`.
struct CaseMapping {
  std::array<std::uint32_t, 3> characters{};
  std::uint32_t count = 1;
};

// What `character` maps to in the case `to`.
CaseMapping MapCase(std::uint32_t character, Case to) noexcept;

}  // namespace bn::unicode
