#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "epub/segment.h"
#include "layout/hyphenator.h"

// Which hyphenator breaks the words of each of a chapter's languages, if
// any does. A table of hyphenation is of one language, which it names
// (Hyphenator::Language()), and it breaks the words of another where that
// one would not: so a run's words are broken by the table of its own
// language, and by none where no table is of it.
//
// A language is named by a tag, as BCP 47 writes one: `de`, `de-AT`,
// `de-1996`. Two tags are of one language where they have the same primary
// subtag, which is what comes before the first hyphen, or the first
// underscore, which some books write in its place; in letters of either
// case. So `de`, `de-AT` and `DE-ch` are of one language, and `gmh`, Middle
// High German, is of another. Some books name a language by its
// three-letter code of ISO 639-2 where it has a two-letter one of ISO
// 639-1, `ger` or `deu` for `de`: every such code is read as its two-letter
// one (LanguageCodeAt()). A tag with no primary subtag is of no language.
//
// A run of a chapter's text is in one of the chapter's languages, by its
// number from 1, or in the book's own, 0 (epub::RunStyle::language). Text
// in the book's own language, where the book names none, is taken to be in
// the reader's default language, which whoever reads the book says. A
// number the chapter has no language of is in no language.
//
// Which hyphenator each number has is worked out once for a chapter, from
// its tags, the book's and the hyphenators', and kept as a pointer for
// each: setting a run looks one up and compares no tags. Working it out
// compares each tag with each hyphenator's language once.

namespace bn::layout {

// A three-letter code of ISO 639-2, and the two-letter code of ISO 639-1
// the same language has.
struct LanguageCode {
  std::string_view three;
  std::string_view two;
};

// How many three-letter codes there are that have a two-letter one, as
// SameLanguage() reads them; and each of them, in small letters, in their
// order: nothing past the last.
std::size_t LanguageCodeCount() noexcept;
LanguageCode LanguageCodeAt(std::size_t index) noexcept;

// Whether `tag` and `language` are tags of one language: the same primary
// subtag, in letters of either case, a three-letter code that has a
// two-letter one being read as that. False where either has none.
bool SameLanguage(std::string_view tag, std::string_view language) noexcept;

class ChapterHyphenators {
 public:
  // The language numbers there are: the book's own and a chapter's.
  static constexpr std::size_t kNumbers = epub::kSegmentLanguages + 1;

  // No hyphenator for any language.
  ChapterHyphenators() noexcept = default;
  // For a chapter whose languages' tags are `chapter`, the first being the
  // language 1, in a book whose own language is `book`, read by a reader
  // whose default language is `fallback`: each language is given the first
  // of `hyphenators` that has a table open of that language. Tags past the
  // first epub::kSegmentLanguages are not looked at. The hyphenators
  // outlast this.
  ChapterHyphenators(std::span<Hyphenator> hyphenators, std::string_view fallback, std::string_view book,
                     std::span<const std::string_view> chapter) noexcept;
  // The same, of the chapter whose segment `chapter` has open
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
