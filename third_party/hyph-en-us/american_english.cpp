#include <array>
#include <cstdint>  // IWYU pragma: keep (the generated table uses std::uint8_t and std::uint32_t)
#include <span>

#include "hyphenation/built_in.h"

namespace bn::hyphenation {
namespace {

// The table bn-hyphen made and its identifier (bytes.cmake).
#include "american_english_bytes.inc"

// From the header of hyph-en-us.tex, the source of the patterns. BuiltIn()
// returns both the table and the notice, so that a program that has the
// table has the notice too.
constexpr char kNotice[] =
    "Hyphenation patterns for American English. Copyright (C) 1990, 2004, 2005 Gerard D.C. Kuiken. "
    "Copying and distribution of this file, with or without modification, are permitted in any medium without "
    "royalty provided the copyright notice and this notice are preserved. "
    "They include the patterns and exceptions of Donald E. Knuth's hyphen.tex.";

// The built-in tables: TeX's patterns for American English, whose table
// names its language as `en-US` (third_party/hyph-en-us/CMakeLists.txt).
constexpr std::array<Patterns, 1> kBuiltIn = {Patterns{.table = kTable, .notice = kNotice, .id = kTableId}};

}  // namespace

std::span<const Patterns> BuiltIn() noexcept { return kBuiltIn; }

}  // namespace bn::hyphenation
