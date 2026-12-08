#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

// The characters that HTML's names stand for.
//
// A document of a book may write a character by the name that HTML gives
// it: `&nbsp;`, `&mdash;`, `&eacute;`. XML defines five of them. The parser
// reports the others by name (xml.h), and HtmlEntity() returns the
// character that each name stands for.

namespace bn::epub {

// How many names HtmlEntity() knows: the 252 of HTML 4.01, and `apos`.
inline constexpr std::size_t kHtmlEntities = 253;

// The character that the name stands for in HTML: `nbsp` is U+00A0. The
// name comes without its `&` and its `;`, and must match exactly: `Aacute`
// and `aacute` are two characters. Returns 0 for any other name.
std::uint32_t HtmlEntity(std::string_view name) noexcept;

}  // namespace bn::epub
