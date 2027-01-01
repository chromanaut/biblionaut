#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

// The characters that HTML names represent. A book's document can write a
// character by its HTML name, such as `&nbsp;`, `&mdash;`, or `&eacute;`. XML
// defines only five names, so the XML parser reports the others to its handler
// (epub/xml.h), which finds the character with HtmlEntity().

namespace bn::epub {

// How many names HtmlEntity() knows: the 252 names of HTML 4.01, and `apos`.
inline constexpr std::size_t kHtmlEntities = 253;

// Returns the character that `name` represents, or 0 if HTML does not define
// the name: `nbsp` is U+00A0. Pass the name without its `&` and `;`. The case
// matters: `Aacute` and `aacute` are different characters.
std::uint32_t HtmlEntity(std::string_view name) noexcept;

}  // namespace bn::epub
