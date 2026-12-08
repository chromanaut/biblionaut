#pragma once

#include <cstdint>
#include <span>
#include <string_view>

// The built-in hyphenation tables (hyphenation/built_in.h), and how the
// screens and checks that lay out text in one language find theirs.

namespace bn::reader {

// The bytes of the first built-in table for `language`, as
// layout::SameLanguage() compares languages; empty if there is none, or if
// `language` is empty. Opens each table to read the language it names.
std::span<const std::uint8_t> BuiltInTableOf(std::string_view language) noexcept;

}  // namespace bn::reader
