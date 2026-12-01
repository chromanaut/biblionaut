#include <array>
#include <cstdint>
#include <span>

#include "hyphenation/built_in.h"

namespace bn::hyphenation {
namespace {

// The table bn-hyphen made, as the build wrote it out (bytes.cmake).
constexpr std::uint8_t kTable[] = {
#include "american_english_bytes.inc"
};

// From the header of hyph-en-us.tex, which the patterns come from. Both are
// in what BuiltIn() gives, so that a program with the table has the notice
// too.
constexpr char kNotice[] =
    "Hyphenation patterns for American English. Copyright (C) 1990, 2004, 2005 Gerard D.C. Kuiken. "
    "Copying and distribution of this file, with or without modification, are permitted in any medium without "
    "royalty provided the copyright notice and this notice are preserved. "
    "They include the patterns and exceptions of Donald E. Knuth's hyphen.tex.";

// The tables there are: TeX's patterns for American English, whose table
// says it is of `en-US` (third_party/hyph-en-us/CMakeLists.txt).
constexpr std::array<Patterns, 1> kBuiltIn = {Patterns{.table = kTable, .notice = kNotice}};

}  // namespace

std::span<const Patterns> BuiltIn() noexcept { return kBuiltIn; }

}  // namespace bn::hyphenation
