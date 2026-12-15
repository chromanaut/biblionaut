#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "epub/style_stack.h"

// Puts a book's text in the case that CSS's `text-transform` asks for, as
// the importer reads it: each letter in uppercase, each in lowercase, or the
// first letter of each word in titlecase (`capitalize`). It maps each
// character by Unicode's full case mappings that hold in every language
// (unicode/case.h), so `ß` becomes `SS` in uppercase. It leaves out the
// mappings that depend on the language or on the letters around a
// character: a capital sigma at the end of a word becomes `σ` in lowercase,
// not `ς`, and a Turkish `i` becomes `I` in uppercase, not `İ`.
//
// A word, for `capitalize`, is a run of characters between separators:
// white space, punctuation and symbols. An apostrophe, a period or a middle
// dot between two letters stays inside the word, so "don't" and "l·lí" are
// each one word, and a hyphen does not, so "jean-paul" is two. Digits are
// part of a word, so "3rd" has no first letter to capitalize. Combining
// marks, a soft hyphen and the joiners between characters change nothing.
// The caser tells separators by blocks of Unicode where punctuation and
// symbols are, not by a table of every character: a character of a block
// of letters is part of a word. CSS capitalizes a first letter only if it is
// lowercase, and so does the caser: it maps a letter to titlecase only if
// it changes in uppercase.
//
// A word goes on across the text of several elements, so the caser follows
// all of a block's text, cased or not: Case() the text to case, and Pass()
// any other. The caller calls Reset() where one block ends and the next
// begins, and where a line ends.
//
// Bytes that are not UTF-8 pass through unchanged, and change nothing about
// words. A character that its text cuts in two counts as such bytes.
//
// Work: Case() decodes each character once and maps it with at most two
// lookups in Unicode's tables (unicode::MapCase()), and tells a separator by
// a few comparisons. Pass() reads its text backward from the end, as far as
// the last character that is part of a word or separates words: for nearly
// all text one or two characters, and at most every byte of the text.
//
// Used by one task.

namespace bn::epub {

class TextCaser {
 public:
  // The most bytes that Case() writes for a character: a character of two
  // bytes can map to three of two bytes each, and none maps to more.
  static constexpr std::size_t kMostCasedBytes = 6;

  // What Case() did: how many bytes of the text it read, and how many it
  // wrote.
  struct Cased {
    std::size_t read = 0;
    std::size_t written = 0;
  };

  // Ends a word: the next letter begins one.
  void Reset() noexcept { word_ = Word::kOutside; }

  // Writes the start of `text` into `out` in the case that `transform` asks
  // for, as many whole characters as `out` holds. It reads at least one
  // character where `out` holds kMostCasedBytes or more. With kNone it
  // copies the text and follows its words, as Pass() does.
  Cased Case(std::string_view text, StyleTransform transform, std::span<char> out) noexcept;

  // Follows text that is not cased: where its last word ends.
  void Pass(std::string_view text) noexcept;

  // Whether the next character that is part of a word begins one.
  bool BeginsWord() const noexcept { return word_ != Word::kInside && word_ != Word::kJoined; }

 private:
  // What a character is to a word.
  enum class Role : std::uint8_t {
    kWord,         // Part of a word.
    kSeparator,    // Ends a word.
    kJoiner,       // Inside a word between two of its characters, and otherwise a separator.
    kTransparent,  // Changes nothing: a combining mark, a soft hyphen, a joiner or a direction mark.
  };
  // Where the text is with respect to words.
  enum class Word : std::uint8_t {
    kOutside,  // Not in a word.
    kInside,   // After a character of a word.
    kJoined,   // After a word's character and a joiner.
  };

  static Role RoleOf(std::uint32_t character) noexcept;
  // The word state after a character of the role `role`.
  static Word After(Word word, Role role) noexcept;

  Word word_ = Word::kOutside;
};

}  // namespace bn::epub
