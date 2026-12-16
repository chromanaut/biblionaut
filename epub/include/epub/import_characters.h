#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace bn::epub {

// The kinds of character that the chapter importer (epub/chapter_import.h)
// tells apart in a book's text: what may stand before the letter of a drop
// cap, what a row of ornaments between two scenes is made of, and what ends a
// sentence (docs/chapter-import.md). The functions that test one character
// take its Unicode code point.

// The character that begins `text`, which must not be empty; for bytes that
// are not a character, the replacement character, which is neither a letter
// nor a mark, nor any other kind of character below.
std::uint32_t CharacterOf(std::string_view text) noexcept;

// A quotation mark, or one of the marks that open a Spanish sentence: what may
// stand before the letter of a drop cap.
bool IsMark(std::uint32_t character) noexcept;

// A blank, or a sign that books set in a row as an ornament between two
// scenes: an asterisk, a dash, a bullet, a dagger, or a sign from the blocks of
// arrows, operators, shapes and dingbats. The characters with no width that may
// stand among them count as blanks. A number sign and a full stop are not
// ornaments, because a title may begin with one (`#1`), and its first letters
// would then stand closer together than the rest.
bool IsOrnament(std::uint32_t character) noexcept;

// How many bytes of `text` come before its first character that is neither a
// blank nor an ornament: all of them if it has no such character.
std::size_t OrnamentBytes(std::string_view text) noexcept;

// A mark that closes after the end of a sentence: a quotation mark or a
// bracket, of the Latin alphabets or of Chinese and Japanese.
bool IsCloser(std::uint32_t character) noexcept;

// A full stop, a question mark, an exclamation mark or an ellipsis (IsStop());
// and the Chinese and Japanese full stop, question mark and exclamation mark,
// which take no space after them (IsWideStop()).
bool IsStop(std::uint32_t character) noexcept;
bool IsWideStop(std::uint32_t character) noexcept;

// A letter of the Latin, Greek or Cyrillic alphabets, approximately: the
// Unicode blocks of those alphabets, excluding the signs and marks in them that
// books use.
bool IsLetter(std::uint32_t character) noexcept;

// Whether `alt` is one letter, with or without one or two quotation marks
// before it, and nothing else: the alternative text of a picture that stands
// for a paragraph's first letter.
bool IsOneLetter(std::string_view alt) noexcept;

}  // namespace bn::epub
