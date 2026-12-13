#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

// The quotation marks that a quote shows in each language, as Unicode's CLDR
// gives them (THIRD_PARTY.md): the marks that open and close a quotation, and
// those that open and close a quotation inside another.
//
// CSS chooses the marks by how deeply quotations are nested when the quote
// comes: the first pair for a quotation inside none, and the second pair for
// any quotation inside another.

namespace bn::epub {

struct QuoteMarks {
  char16_t open = u'\u201C';
  char16_t close = u'\u201D';
  char16_t innerOpen = u'\u2018';
  char16_t innerClose = u'\u2019';

  friend bool operator==(const QuoteMarks&, const QuoteMarks&) = default;
};

// The marks of the language that a language tag names ("fr", "de-CH",
// "pt_BR"), by its first subtag, ignoring the case of its letters; or, where
// CLDR gives the tag's script or region marks of their own, those: Chinese in
// its traditional script ("zh-Hant", or a region where that script is likely,
// such as "zh-TW"), Portuguese in Portugal and the regions that take its marks
// ("pt-PT", "pt-AO"), and French in Canada and in Switzerland ("fr-CA",
// "fr-CH"). Returns English's (U+201C, U+201D, U+2018, U+2019), which are
// CLDR's own default, for a language for which CLDR gives no other marks, and
// for a tag whose first subtag is not two or three letters, an empty tag
// among them.
QuoteMarks QuoteMarksOf(std::string_view tag) noexcept;

// How many languages have marks other than English's.
std::size_t QuoteMarkLanguages() noexcept;

}  // namespace bn::epub
