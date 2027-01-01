#pragma once

#include <cstddef>
#include <string_view>

#include "core/text.h"
#include "epub/xml.h"

// Helpers for the names and the lists of words in a book's XML. Only this
// part's own sources use them.

namespace bn::epub {

// These compare without regard to the case of ASCII letters.
using core::AsciiLower;
using core::SameButForCase;

// Returns whether an attribute is a `type` with a prefix, such as `epub:type`.
// A `type` without a prefix has another meaning: a link's media type, or how an
// `ol` numbers its items.
inline bool IsPrefixedType(std::string_view name) noexcept { return name.size() > 4 && XmlLocalName(name) == "type"; }

// Returns whether `word` is one of the words in `list`, which white space
// separates.
inline bool HasWord(std::string_view list, std::string_view word) noexcept {
  std::size_t start = 0;
  for (std::size_t i = 0; i <= list.size(); ++i) {
    if (i == list.size() || core::IsXmlSpace(list[i])) {
      if (std::string_view(list.data() + start, i - start) == word) {
        return true;
      }
      start = i + 1;
    }
  }
  return false;
}

}  // namespace bn::epub
