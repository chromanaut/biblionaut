#pragma once

#include <cstddef>
#include <string>

// Prints a chapter of a bundle as text, writes a chapter from the same text,
// and finds a place in a chapter. docs/segment.md (The tool) shows an example.
//
// The text has a line for each part of a chapter, in the document's order:
//
//   chapter STATE REASON SOURCE-BYTES     STATE is whole, cut-short, or started
//   language TAG                          one line for each language of the text but the book's
//   size PICTURE WIDTH HEIGHT             one line for each picture whose size is known
//   block KIND LEVEL SOURCE [FIELD...]    KIND is paragraph, heading, list-item, picture,
//                                         rule, table-cell, or a number; SOURCE is - if unknown
//   text TEXT
//   style BITS BOOK-BITS FAMILY LANGUAGE SIZE LETTER-SPACING
//   link KIND CHAPTER [FRAGMENT]          KIND is inside, note, outside, inferred-note, or backlink
//   endlink
//   picture NUMBER BITS W W W H H H [ALT] the width and the height, each in em, px, and percent
//   id NAME                               in a block, or between two blocks
//   end [carried-on]                      the block's end; carried-on if the next block continues it
//
// A FIELD of a block's style is NAME=VALUES, with a star after it if the book's
// style sheets set it. The names are align, direction, size, line, indent,
// left, right, before, after, breaking, depths, marker, table, width, height,
// and starts. The values are numbers as the format stores them, separated by
// commas. The values of `marker` are the marker and its number, and then five
// numbers for each outer item's marker: the marker, its number, and its offset
// in em, px, and percent. A star after FAMILY means that the book named the
// family.
//
// A backslash, or a byte under 0x20, appears as \xNN. Lines that begin with #
// describe the chapter, and WriteChapter() ignores them and empty lines. It
// rejects a chapter whose STATE is started.

namespace bn::tools {

// These return the program's exit status.

// Prints chapter `number` of the bundle at `path`.
int PrintChapter(const std::string& path, std::size_t number);

// Writes the chapter that the file at `textPath` describes into the bundle at
// `path` as chapter `number`, and commits it.
int WriteChapter(const std::string& path, std::size_t number, const std::string& textPath);

// Finds a place in chapter `number`, and prints it. `what` is "block",
// "characters", "source", or "id", and `value` is the number or the id.
int FindInChapter(const std::string& path, std::size_t number, const std::string& what, const std::string& value);

}  // namespace bn::tools
