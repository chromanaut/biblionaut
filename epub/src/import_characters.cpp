#include "epub/import_characters.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

#include "core/utf8.h"
#include "unicode/composition.h"

namespace bn::epub {

std::uint32_t CharacterOf(std::string_view text) noexcept {
  const core::Character character = core::CharacterAt(text, 0);
  return character.good ? character.codePoint : core::kReplacementCharacter;
}

bool IsMark(std::uint32_t character) noexcept {
  constexpr std::array<std::uint32_t, 14> kMarks = {0x22,   0x27,   0xA1,   0xAB,   0xBB,   0xBF,   0x2018,
                                                    0x2019, 0x201A, 0x201C, 0x201D, 0x201E, 0x2039, 0x203A};
  return std::ranges::contains(kMarks, character);
}

bool IsOrnament(std::uint32_t character) noexcept {
  struct Run {
    std::uint16_t first;
    std::uint16_t last;
  };
  constexpr std::array<Run, 18> kOrnaments = {{
      {0x0000, 0x0020},  // The control characters and the space
      {0x002A, 0x002B},  // * +
      {0x002D, 0x002D},  // -
      {0x003D, 0x003D},  // =
      {0x005F, 0x005F},  // _
      {0x007E, 0x007E},  // ~
      {0x00A0, 0x00A0},  // The no-break space
      {0x00AD, 0x00AD},  // The soft hyphen
      {0x00B7, 0x00B7},  // The middle dot
      {0x2000, 0x2015},  // The spaces of fixed widths, the marks of direction, and the hyphens and dashes
      {0x2020, 0x202F},  // Daggers, bullets, dot leaders, the ellipsis, line separators, and the narrow space
      {0x2042, 0x2043},  // The asterism and the hyphen bullet
      {0x204E, 0x2053},  // The low asterisk, two asterisks, and the swung dash
      {0x2055, 0x206F},  // The flower, the marks of four and five dots, and the invisible characters
      {0x2190, 0x2BFF},  // Arrows, operators, boxes, shapes, symbols, and dingbats
      {0x3000, 0x3000},  // The ideographic space
      {0xFE00, 0xFE0F},  // The variation selectors
      {0xFEFF, 0xFEFF},  // The zero width no-break space
  }};
  return std::ranges::any_of(kOrnaments,
                             [character](Run run) { return character >= run.first && character <= run.last; });
}

std::size_t OrnamentBytes(std::string_view text) noexcept {
  std::string_view rest = text;
  while (!rest.empty() && IsOrnament(CharacterOf(rest))) {
    rest.remove_prefix(std::min(core::CharacterBytes(rest.front()), rest.size()));
  }
  return text.size() - rest.size();
}

bool IsCloser(std::uint32_t character) noexcept {
  constexpr std::array<std::uint32_t, 14> kClosers = {0x22,   0x27,   0x29,   0x5D,   0xBB,   0x2019, 0x201D,
                                                      0x203A, 0x3009, 0x300B, 0x300D, 0x300F, 0xFF09, 0xFF63};
  return std::ranges::find(kClosers, character) != kClosers.end();
}

bool IsStop(std::uint32_t character) noexcept {
  return character == '.' || character == '!' || character == '?' || character == 0x2026;
}

bool IsWideStop(std::uint32_t character) noexcept {
  return character == 0x3002 || character == 0xFF01 || character == 0xFF1F || character == 0xFF61;
}

bool IsLetter(std::uint32_t character) noexcept {
  if (character < 0x80) {
    return (character >= 'A' && character <= 'Z') || (character >= 'a' && character <= 'z');
  }
  if (character >= 0xC0 && character <= 0x24F) {
    return character != 0xD7 && character != 0xF7;  // The multiplication and division signs.
  }
  return (character >= 0x370 && character <= 0x3FF && character != 0x37E && character != 0x387) ||
         (character >= 0x400 && character <= 0x52F && (character < 0x482 || character > 0x489)) ||
         (character >= 0x1E00 && character <= 0x1FFF);
}

bool IsOneLetter(std::string_view alt) noexcept {
  bool letter = false;
  for (unsigned marks = 0; !alt.empty(); ++marks) {
    const std::uint32_t character = CharacterOf(alt);
    alt.remove_prefix(std::min(core::CharacterBytes(alt.front()), alt.size()));
    if (letter ? !unicode::IsCombiningMark(character) : !IsLetter(character) && (!IsMark(character) || marks == 2)) {
      return false;
    }
    letter = letter || IsLetter(character);
  }
  return letter;
}

}  // namespace bn::epub
