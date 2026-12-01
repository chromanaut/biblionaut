#pragma once

#include <cstdint>
#include <span>
#include <string_view>

// The built-in tables of hyphenation (hyphenation/built_in.h), as the
// screens and checks that set text of one language look for theirs.

namespace bn::reader {

// The bytes of the first built-in table that is of `language`, as
// layout::SameLanguage() has it; nothing if none is, or if `language` is
// nothing. Each table is opened to read the language it says it is of.
std::span<const std::uint8_t> BuiltInTableOf(std::string_view language) noexcept;

}  // namespace bn::reader
