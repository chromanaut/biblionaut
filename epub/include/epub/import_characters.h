#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace bn::epub {

// Classifies characters of a book's text for the chapter importer
// (epub/chapter_import.h): the marks before the letter of a drop cap,
// ornaments, letters, and the characters that end a sentence.
// docs/chapter-import.md explains how the importer uses each kind. A
// `character` is a Unicode code point.

// Returns the first character of `text`, which must not be empty. Returns
// U+FFFD (the replacement character) for bytes that are not a character. U+FFFD
// belongs to none of the kinds below.
std::uint32_t CharacterOf(std::string_view text) noexcept;

// Returns whether a character may come before the letter of a drop cap: a
// quotation mark, or the inverted mark that opens a Spanish question or
// exclamation.
bool IsMark(std::uint32_t character) noexcept;

// Returns whether a character is a blank, or a sign that books repeat in a row
// as an ornament between two scenes. Examples are asterisks, dashes, bullets,
// daggers, arrows, and dingbats. Characters without width, such as variation
// selectors, count as blanks.
//
// A number sign and a full stop are not ornaments, because a title may begin
// with one (`#1`), and the importer removes the letter spacing from ornaments
// at the start of a block.
bool IsOrnament(std::uint32_t character) noexcept;

// Returns how many bytes of `text` come before its first character that is
// neither a blank nor an ornament. Returns the length of `text` if it has no
// such character.
std::size_t OrnamentBytes(std::string_view text) noexcept;

// Returns whether a character is a quotation mark or a bracket that may follow
// the end of a sentence, in Latin, Chinese, or Japanese text.
bool IsCloser(std::uint32_t character) noexcept;

// IsStop() returns whether a character is a full stop, a question mark, an
// exclamation mark, or an ellipsis. IsWideStop() returns whether a character is
// a Chinese or Japanese full stop, question mark, or exclamation mark, which no
// space follows.
bool IsStop(std::uint32_t character) noexcept;
bool IsWideStop(std::uint32_t character) noexcept;

// Returns whether a character is a letter of the Latin, Greek, or Cyrillic
// alphabets. The test is approximate: it accepts every code point in the main
// Unicode blocks of these alphabets, except the signs and marks that books use.
bool IsLetter(std::uint32_t character) noexcept;

// Returns whether `alt`, the alternative text of a picture, is one letter, with
// at most two marks (IsMark()) before it and any combining marks after it. Such
// a picture shows a paragraph's first letter.
bool IsOneLetter(std::string_view alt) noexcept;

}  // namespace bn::epub
