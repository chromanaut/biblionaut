#pragma once

#include <cstddef>
#include <string_view>

namespace bn::epub {

// The quotation marks of a language, from Unicode's CLDR (THIRD_PARTY.md). CSS
// uses the inner pair for a quotation inside another, however deeply nested.
struct QuoteMarks {
  char16_t open = u'\u201C';
  char16_t close = u'\u201D';
  char16_t innerOpen = u'\u2018';
  char16_t innerClose = u'\u2019';

  friend bool operator==(const QuoteMarks&, const QuoteMarks&) = default;
};

// Returns the marks for a language tag ("fr", "de-CH", "pt_BR"), ignoring case.
// The first subtag, the language, decides, with these exceptions:
//   - Chinese in its traditional script ("zh-Hant", or no script and a region
//     where that script is likely, such as "zh-TW");
//   - Portuguese in Portugal and the regions that use its marks ("pt-PT",
//     "pt-AO");
//   - French in Canada and in Switzerland ("fr-CA", "fr-CH").
// Returns the marks of English, which are CLDR's default, if CLDR has no other
// marks for the language, or if the first subtag is not two or three letters.
QuoteMarks QuoteMarksOf(std::string_view tag) noexcept;

// Returns the number of languages whose marks differ from those of English.
std::size_t QuoteMarkLanguages() noexcept;

}  // namespace bn::epub
