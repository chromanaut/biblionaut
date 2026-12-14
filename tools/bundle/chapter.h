#pragma once

#include <cstddef>
#include <string>
#include <string_view>

// What bn-bundle does with a chapter of a bundle: prints one as text,
// writes one from the same text, and looks for a place in one.
//
// The text has a line for each part of a chapter, in the document's order:
//
//   chapter STATE REASON SOURCE-BYTES     STATE is whole or cut-short
//   language TAG                          one for each the text names
//   size PICTURE WIDTH HEIGHT             one for each picture whose size is known
//   block KIND LEVEL SOURCE [FIELD...]    KIND is paragraph, heading, list-item,
//                                         picture, rule or table-cell, or a number
//   text TEXT
//   style BITS BOOK-BITS FAMILY LANGUAGE SIZE
//   link KIND CHAPTER [FRAGMENT]          KIND is inside, note or outside
//   endlink
//   picture NUMBER BITS W W W H H H [ALT] the three amounts of its width, and of its height
//   id NAME                               in a block, or between two
//   end [carried-on]                      of a block; carried-on where the next carries it on
//
// A FIELD of a block's style is NAME=VALUES, with a star after it if the
// book's own style sheets set it. The names are align, direction, size,
// line, indent, left, right, before, after, breaking, depths, marker, table,
// width and height. The values are numbers with commas between them, as the
// format stores them. The marker's are the marker and its number, and then
// five for each outer item's marker: the marker, its number, and the three
// amounts of its offset. A star after a style's FAMILY means that the book
// named the family.
//
// Text appears as it is, except that a byte under 0x20 and a backslash are
// written as \xNN. A line that begins with # describes the chapter but is
// not part of it, and an empty line holds nothing. `write-chapter` reads
// neither kind of line.

namespace bn::tools {

// Returns text as the tool prints it: each byte that could confuse a program
// that reads the lines is written as its number.
std::string Printable(std::string_view text);

// Prints chapter `number` of the bundle at `path`. Returns the exit status.
int PrintChapter(const std::string& path, std::size_t number);

// Writes the chapter that the text in the file at `textPath` describes into
// the bundle at `path` as chapter `number`, and commits it.
int WriteChapter(const std::string& path, std::size_t number, const std::string& textPath);

// Finds a place in chapter `number`: `what` is block, characters, source or
// id, and `value` is the number or the name.
int FindInChapter(const std::string& path, std::size_t number, const std::string& what, const std::string& value);

}  // namespace bn::tools
