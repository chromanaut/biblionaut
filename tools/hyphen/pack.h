#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

// Builds a table for layout::Hyphenator from a language's hyphenation patterns,
// which are in TeX's notation. docs/hyphenation.md describes the table's
// format.

namespace bn::hyphen_tool {

struct PackOptions {
  // The fewest letters before a break, and after one. Neither may be 0.
  std::uint8_t leftMin = 2;
  std::uint8_t rightMin = 3;
  // The BCP 47 tag of the patterns' language (`de-1996`), of at most
  // layout::Hyphenator::kMaxLanguageBytes bytes.
  std::string language;
};

struct Packed {
  bool ok = false;
  std::string error;  // If `ok` is false, a message that describes the error.
  std::vector<std::uint8_t> table;

  // The sizes of the input and of the table.
  std::size_t patterns = 0;
  std::size_t exceptions = 0;
  std::size_t letters = 0;  // The language's letters.
  std::size_t listed = 0;   // The characters that count as those letters, including capitals.
  std::size_t states = 0;
  std::size_t edges = 0;
  std::size_t valueBytes = 0;
  std::size_t deepest = 0;  // The most letters in a pattern, counting a word's ends.
  std::size_t widest = 0;   // The most edges that leave one state.
  // The number of edges if identical branches were stored separately.
  std::size_t edgesUnshared = 0;
};

// Builds the table for one language. The three inputs are UTF-8 text. Pack()
// ignores everything from a `%` to the end of the line.
//
//   - `patterns`: patterns separated by white space. A pattern consists of
//     letters, with a digit at each position that has a number. A `.` at either
//     end matches the end of a word: `hy3ph`, `.un1`, `4m1p`.
//   - `exceptions`: whole words with a `-` at each hyphenation point, which no
//     pattern can change: `ta-ble`, `present`. May be empty.
//   - `letters`: one line for each letter that has other forms. The line begins
//     with the letter that the patterns use, and then lists the characters that
//     count as the same letter: `aA`, `éÉ`. If `letters` is empty, a to z have
//     their capitals as other forms, and no other letter has any.
Packed Pack(std::string_view patterns, std::string_view exceptions, std::string_view letters,
            const PackOptions& options);

}  // namespace bn::hyphen_tool
