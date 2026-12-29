#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

#include "dice.h"

// Made-up words and hyphenation patterns, for tests that compare two ways of
// hyphenating over many patterns that nobody chose.

namespace bn::test {

// A word of `length` letters from the first `letters` of the alphabet.
inline std::string MadeUpWord(Dice& dice, std::size_t length, std::uint32_t letters) {
  std::string word;
  for (std::size_t i = 0; i < length; ++i) {
    word += static_cast<char>('a' + dice.Below(letters));
  }
  return word;
}

// A pattern of up to six of those letters, with a number at some positions, and
// sometimes a word's end at either end of it.
inline std::string MadeUpPattern(Dice& dice, std::uint32_t letters) {
  std::string pattern;
  if (dice.Below(6) == 0) {
    pattern += '.';
  }
  const std::size_t length = dice.Between(1, 6);
  for (std::size_t i = 0; i <= length; ++i) {
    if (dice.Below(3) == 0) {
      pattern += static_cast<char>('0' + dice.Below(10));
    }
    if (i < length) {
      pattern += static_cast<char>('a' + dice.Below(letters));
    }
  }
  if (dice.Below(6) == 0) {
    pattern += '.';
  }
  return pattern;
}

}  // namespace bn::test
