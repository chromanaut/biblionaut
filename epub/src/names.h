#pragma once

#include <algorithm>
#include <cstddef>
#include <string_view>

#include "epub/xml.h"

// Helpers for the names and the lists of words in a book's XML, used only by
// this part's own sources.

namespace bn::epub {

constexpr char AsciiLower(char ch) noexcept { return ch >= 'A' && ch <= 'Z' ? static_cast<char>(ch - 'A' + 'a') : ch; }

// Whether two names are the same except for the case of ASCII letters.
inline bool SameButForCase(std::string_view a, std::string_view b) noexcept {
  return a.size() == b.size() &&
         std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) { return AsciiLower(x) == AsciiLower(y); });
}

// Whether an attribute is a `type` with a prefix, as `epub:type` is. A `type`
// with none is something else: the kind of file a link leads to, or how an
// `ol` numbers its items.
inline bool IsPrefixedType(std::string_view name) noexcept { return name.size() > 4 && XmlLocalName(name) == "type"; }

// Whether `word` is one of the space-separated words in `list`.
inline bool HasWord(std::string_view list, std::string_view word) noexcept {
  std::size_t start = 0;
  for (std::size_t i = 0; i <= list.size(); ++i) {
    if (i == list.size() || list[i] == ' ' || list[i] == '\t' || list[i] == '\n' || list[i] == '\r') {
      if (std::string_view(list.data() + start, i - start) == word) {
        return true;
      }
      start = i + 1;
    }
  }
  return false;
}

}  // namespace bn::epub
