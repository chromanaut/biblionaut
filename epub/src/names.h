#pragma once

#include <cstddef>
#include <string_view>

#include "core/text.h"
#include "epub/xml.h"

// Helpers for the names and the lists of words in a book's XML, used only by
// this part's own sources.

namespace bn::epub {

// Names compared regardless of the case of their ASCII letters (core/text.h).
using core::AsciiLower;
using core::SameButForCase;

// Whether an attribute is a `type` with a prefix, as `epub:type` is. A `type`
// with none is something else: the kind of file a link leads to, or how an
// `ol` numbers its items.
inline bool IsPrefixedType(std::string_view name) noexcept { return name.size() > 4 && XmlLocalName(name) == "type"; }

// Whether `word` is one of the space-separated words in `list`.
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
