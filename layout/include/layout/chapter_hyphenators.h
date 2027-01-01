#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "epub/segment.h"
#include "layout/hyphenator.h"

namespace bn::layout {

// An ISO 639-2 three-letter code, and the ISO 639-1 two-letter code of the same
// language.
struct LanguageCode {
  std::string_view three;
  std::string_view two;
};

// The three-letter codes that SameLanguage() replaces with two-letter codes, in
// lowercase and in alphabetical order. LanguageCodeAt() returns an empty code
// if `index` is LanguageCodeCount() or more.
std::size_t LanguageCodeCount() noexcept;
LanguageCode LanguageCodeAt(std::size_t index) noexcept;

// Returns whether two BCP 47 tags name the same language. The function compares
// only the primary subtags, ignores case, and treats a three-letter code as its
// two-letter equivalent: `en-US`, `EN_gb`, and `eng` are the same language. It
// returns false if either tag has no primary subtag.
bool SameLanguage(std::string_view tag, std::string_view language) noexcept;

// Stores which hyphenator to use for each language number of a chapter's text
// (epub::RunStyle::language). 0 is the language of the book, and the numbers
// from 1 are the languages that the chapter's segment lists. A language has no
// hyphenator if none of the tables is for that language.
// docs/hyphenation.md (Choosing a table by language) explains the rules.
class ChapterHyphenators {
 public:
  // The number of language numbers: one for the book, and the rest for a
  // chapter's languages.
  static constexpr std::size_t kNumbers = epub::kSegmentLanguages + 1;

  // Assigns no hyphenator to any language.
  ChapterHyphenators() noexcept = default;
  // Assigns each language the first of `hyphenators` that has an open table for
  // that language. `book` is the tag of the book's language. If `book` is
  // empty, the constructor uses `fallback`. `chapter` has the tags of languages
  // 1 and up, and the constructor ignores tags after the first
  // epub::kSegmentLanguages. The hyphenators must outlast this object.
  ChapterHyphenators(std::span<Hyphenator> hyphenators, std::string_view fallback, std::string_view book,
                     std::span<const std::string_view> chapter) noexcept;
  // The same, with the tags of the segment that `chapter` has open.
  ChapterHyphenators(std::span<Hyphenator> hyphenators, std::string_view fallback, std::string_view book,
                     const epub::SegmentReader& chapter) noexcept;

  // Returns the hyphenator for a language number, or null if it has none.
  Hyphenator* For(std::uint8_t language) const noexcept { return language < kNumbers ? which_[language] : nullptr; }

 private:
  void Choose(std::span<Hyphenator> hyphenators, std::string_view fallback, std::string_view book,
              std::span<const std::string_view> chapter) noexcept;

  std::array<Hyphenator*, kNumbers> which_{};
};

}  // namespace bn::layout
