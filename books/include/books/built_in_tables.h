#pragma once

#include <cstdint>
#include <span>
#include <string_view>

// Finds the hyphenation table for a language among those compiled into the
// firmware (hyphenation/built_in.h).

namespace bn::reader {

// The language to assume for plain text, and for a book that does not name its
// language.
inline constexpr std::string_view kDefaultLanguage = "en";

// Returns the first built-in table for `language`, as layout::SameLanguage()
// compares languages. Returns an empty span if there is none, or if `language`
// is empty. Opens each table to read its language.
std::span<const std::uint8_t> BuiltInTableOf(std::string_view language) noexcept;

}  // namespace bn::reader
