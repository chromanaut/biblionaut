#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "epub/style_stack.h"

namespace bn::epub {

// Puts a book's text in the case that CSS `text-transform` specifies:
// uppercase, lowercase, or the first letter of each word in titlecase
// (`capitalize`). docs/text-caser.md defines a word, and lists the case
// mappings that the caser leaves out.
//
// A word can continue across elements, so the caller must pass the caser all
// the text that a block shows, in order: the text that has a transform to
// Case(), and any other text to Pass(). Call Reset() where a block begins or
// ends, and at a line break.
//
// Bytes that are not UTF-8 pass through unchanged, and do not affect words. If
// a piece of text ends inside a character, the caser treats both parts of that
// character as such bytes.
//
// Used by one task.
class TextCaser {
 public:
  // The most bytes that Case() writes for one character: three characters of
  // two bytes each.
  static constexpr std::size_t kMostCasedBytes = 6;

  // The numbers of bytes that Case() read and wrote.
  struct Cased {
    std::size_t read = 0;
    std::size_t written = 0;
  };

  // Ends the current word, so that the next letter begins a new one.
  void Reset() noexcept { word_ = Word::kOutside; }

  // Writes `text` to `out` in the case `transform`, and stops before the first
  // character that does not fit. Call it again with the rest of the text. It
  // reads at least one character if `out` has kMostCasedBytes or more. With
  // kNone it copies the text.
  Cased Case(std::string_view text, StyleTransform transform, std::span<char> out) noexcept;

  // Records whether `text`, which has no transform, ends inside a word. It
  // reads backward from the end, and for most text only one or two characters.
  void Pass(std::string_view text) noexcept;

  // Returns whether the next letter or digit begins a word.
  bool BeginsWord() const noexcept { return word_ != Word::kInside && word_ != Word::kJoined; }

 private:
  // The effect of a character on words.
  enum class Role : std::uint8_t {
    kWord,         // Part of a word.
    kSeparator,    // Ends a word.
    kJoiner,       // Part of a word between two kWord characters, and otherwise a separator.
    kTransparent,  // No effect: a combining mark, a soft hyphen, an invisible joiner, or a direction mark.
  };
  // The position in the text, relative to a word.
  enum class Word : std::uint8_t {
    kOutside,  // Not in a word.
    kInside,   // After a kWord character.
    kJoined,   // After a kWord character and a kJoiner character.
  };

  static Role RoleOf(std::uint32_t character) noexcept;
  // Returns the state that follows `word` after a character of the role `role`.
  static Word After(Word word, Role role) noexcept;

  Word word_ = Word::kOutside;
};

}  // namespace bn::epub
