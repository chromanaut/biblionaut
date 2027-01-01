#pragma once

#include <array>
#include <cstdint>

// Unicode's default case conversion (the Unicode Standard, 3.13), from tables
// that the build makes (third_party/unicode/CMakeLists.txt). The tables are
// constant data, which stays in flash on a device. docs/text-caser.md
// describes them.
//
// The tables have the mappings that apply in every language and context. They
// leave out the conditional mappings of SpecialCasing.txt: the final sigma,
// which depends on the letters around it, and the mappings of Lithuanian,
// Turkish, and Azeri.
//
// Work: a few comparisons for a character below U+0080, and at most three
// binary searches for any other.

namespace bn::unicode {

// The case to which a character is mapped.
enum class Case : std::uint8_t { kUpper, kLower, kTitle };

// The result of a mapping: `count` characters, one to three, at the start of
// `characters`.
struct CaseMapping {
  std::array<std::uint32_t, 3> characters{};
  std::uint32_t count = 1;
};

// Returns what `character` maps to in the case `to`: one character, or two or
// three. `ß`, for example, maps to `SS` in uppercase and to `Ss` in titlecase.
// A character without a mapping maps to itself.
CaseMapping MapCase(std::uint32_t character, Case to) noexcept;

}  // namespace bn::unicode
