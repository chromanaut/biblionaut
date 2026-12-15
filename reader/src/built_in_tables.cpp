#include "reader/built_in_tables.h"

#include "hyphenation/built_in.h"
#include "layout/chapter_hyphenators.h"
#include "layout/hyphenator.h"

namespace bn::reader {

std::span<const std::uint8_t> BuiltInTableOf(std::string_view language) noexcept {
  for (const hyphenation::Patterns& patterns : hyphenation::BuiltIn()) {
    layout::Hyphenator hyphenator;
    if (hyphenator.Open(patterns.table) == layout::HyphenStatus::kOk &&
        layout::SameLanguage(language, hyphenator.Language())) {
      return patterns.table;
    }
  }
  return {};
}

}  // namespace bn::reader
