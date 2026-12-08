#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "epub/segment.h"
#include "layout/hyphenator.h"

// Which hyphenator breaks the words of each of a chapter's languages, if any
// does. A hyphenation table is for one language, which it names
// (Hyphenator::Language()), and it would break the words of another language
// in places where that language does not break them. So ChapterHyphenators
// gives a run the table of the run's own language, and no table where none
// is for that language.
//
// A language is named by a tag, as BCP 47 writes one: `de`, `de-AT`,
// `de-1996`. Two tags are of the same language when they have the same
// primary subtag, compared case-insensitively. The primary subtag is the
// part before the first hyphen, or before the first underscore, which some
// books write in its place. So `de`, `de-AT` and `DE-ch` are of one
// language, and `gmh`, Middle High German, is of another. Some books name a
// language by its ISO 639-2 three-letter code where ISO 639-1 gives it a
// two-letter code, such as `ger` or `deu` for `de`. SameLanguage() treats
// every such code as its two-letter code (LanguageCodeAt()). A tag with no
// primary subtag is of no language.
//
// A run of a chapter's text is in one of the chapter's languages, given by
// its number from 1, or in the book's own language, 0
// (epub::RunStyle::language). Where the book names no language, text in the
// book's own language counts as being in the reader's default language,
// which the person reading the book chooses. A number for which the chapter
// has no language is in no language.
//
// ChapterHyphenators decides once for a chapter which hyphenator each number
// has, from the chapter's tags, the book's tag and the hyphenators' tags, and
// stores a pointer for each number. So laying out a run looks up a pointer
// and compares no tags. Deciding compares each tag with each hyphenator's
// language once.

namespace bn::layout {

// A three-letter code of ISO 639-2, and the two-letter code of ISO 639-1
// the same language has.
struct LanguageCode {
  std::string_view three;
  std::string_view two;
};

// How many three-letter codes have a two-letter code, as SameLanguage()
// reads them, and each of them, in lowercase, in order. LanguageCodeAt()
// returns an empty code past the last.
std::size_t LanguageCodeCount() noexcept;
LanguageCode LanguageCodeAt(std::size_t index) noexcept;

// Whether `tag` and `language` are tags of the same language: the same
// primary subtag, compared case-insensitively, with a three-letter code that
// has a two-letter code read as that two-letter code. False where either
// has no primary subtag.
bool SameLanguage(std::string_view tag, std::string_view language) noexcept;

class ChapterHyphenators {
 public:
  // The language numbers there are: the book's own and a chapter's.
  static constexpr std::size_t kNumbers = epub::kSegmentLanguages + 1;

  // No hyphenator for any language.
  ChapterHyphenators() noexcept = default;
  // For a chapter whose languages' tags are `chapter`, the first being
  // language 1, in a book whose own language is `book`, read by a reader
  // whose default language is `fallback`: gives each language the first of
  // `hyphenators` that has a table of that language open. It ignores tags
  // past the first epub::kSegmentLanguages. The hyphenators must outlive
  // this object.
  ChapterHyphenators(std::span<Hyphenator> hyphenators, std::string_view fallback, std::string_view book,
                     std::span<const std::string_view> chapter) noexcept;
  // The same, for the chapter whose segment `chapter` has open
  // (epub::SegmentReader::Language()).
  ChapterHyphenators(std::span<Hyphenator> hyphenators, std::string_view fallback, std::string_view book,
                     const epub::SegmentReader& chapter) noexcept;

  // The hyphenator for text in the language with this number, or null.
  Hyphenator* For(std::uint8_t language) const noexcept { return language < kNumbers ? which_[language] : nullptr; }

 private:
  void Choose(std::span<Hyphenator> hyphenators, std::string_view fallback, std::string_view book,
              std::span<const std::string_view> chapter) noexcept;

  std::array<Hyphenator*, kNumbers> which_{};
};

}  // namespace bn::layout
