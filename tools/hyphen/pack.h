#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

// Builds the table that layout/hyphenator.h reads, from a language's
// hyphenation patterns as they are written for TeX.

namespace bn::hyphen_tool {

struct PackOptions {
  // The fewest letters that a word keeps before a break, and after one. The
  // table stores them as the language's own.
  std::uint8_t leftMin = 2;
  std::uint8_t rightMin = 3;
  // The BCP 47 tag of the patterns' language (`de-1996`), no longer than
  // layout::Hyphenator::kMaxLanguageBytes.
  std::string language;
};

struct Packed {
  bool ok = false;
  std::string error;  // If not ok: what is wrong, and the line it is on.
  std::vector<std::uint8_t> table;

  // What went into the table.
  std::size_t patterns = 0;
  std::size_t exceptions = 0;
  std::size_t letters = 0;  // The language's letters,
  std::size_t listed = 0;   // and the characters that stand for them, capitals among them.
  std::size_t states = 0;
  std::size_t edges = 0;
  std::size_t valueBytes = 0;
  std::size_t deepest = 0;  // The most letters in a pattern, counting a word's ends.
  std::size_t widest = 0;   // The most edges that leave one state.
  // How many edges there would be if identical branches were not stored once.
  std::size_t edgesUnshared = 0;
};

// Packs a language.
//
// All three are UTF-8 text in which Pack() ignores anything from a `%` to the
// end of its line.
//
//   - `patterns`: the patterns, with spaces or line ends between them. A
//     pattern is letters with a digit, 0 to 9, wherever it has a number, and
//     may begin or end with a `.` for the end of a word: `hy3ph`, `.un1`,
//     `4m1p`.
//   - `exceptions`: whole words written with a `-` at each place where they
//     may be broken, whose breaks no pattern can then change: `ta-ble`,
//     `present`. May be empty.
//   - `letters`: a line for each letter that has other forms. The first
//     character of the line is the letter as the patterns write it, and the
//     rest are characters that count as that letter: `aA`, `éÉ`. May be
//     empty, and then the lowercase letters a to z have their capitals and no
//     other letter has any other form.
Packed Pack(std::string_view patterns, std::string_view exceptions, std::string_view letters,
            const PackOptions& options);

}  // namespace bn::hyphen_tool
