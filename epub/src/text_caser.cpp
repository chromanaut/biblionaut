#include "epub/text_caser.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "core/utf8.h"
#include "epub/style_stack.h"
#include "unicode/case.h"
#include "unicode/composition.h"

namespace bn::epub {

TextCaser::Role TextCaser::RoleOf(std::uint32_t c) noexcept {
  if (c < 0x80) {
    if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) {
      return Role::kWord;
    }
    return c == '\'' || c == '.' ? Role::kJoiner : Role::kSeparator;
  }
  if (c < 0xC0) {
    // Latin-1: controls, the no-break space, punctuation, symbols, and three
    // letters.
    switch (c) {
      case 0xAA:  // ª
      case 0xB5:  // µ
      case 0xBA:  // º
        return Role::kWord;
      case 0xAD:  // A soft hyphen.
        return Role::kTransparent;
      case 0xB7:  // A middle dot.
        return Role::kJoiner;
      default:
        return Role::kSeparator;
    }
  }
  if (c == 0xD7 || c == 0xF7) {  // × and ÷.
    return Role::kSeparator;
  }
  if ((c >= 0x300 && c <= 0x36F) || (unicode::MayCompose(c) && unicode::CombiningClass(c) != 0)) {
    return Role::kTransparent;  // A combining mark.
  }
  if (c >= 0x2000 && c <= 0x206F) {
    // General Punctuation: spaces, dashes, quotation marks, other punctuation,
    // invisible joiners, and direction marks.
    if (c == 0x2018 || c == 0x2019 || c == 0x2024 || c == 0x2027) {
      return Role::kJoiner;  // Quotation marks used as apostrophes, a one-dot leader, and a hyphenation point.
    }
    if ((c >= 0x200C && c <= 0x200F) || (c >= 0x202A && c <= 0x202E) || c >= 0x2060) {
      return Role::kTransparent;
    }
    return Role::kSeparator;
  }
  if (c >= 0xFF00 && c <= 0xFF65) {
    // Full-width forms of ASCII, and half-width CJK punctuation.
    if ((c >= 0xFF10 && c <= 0xFF19) || (c >= 0xFF21 && c <= 0xFF3A) || (c >= 0xFF41 && c <= 0xFF5A)) {
      return Role::kWord;
    }
    return c == 0xFF07 || c == 0xFF0E ? Role::kJoiner : Role::kSeparator;
  }
  if ((c >= 0xFE00 && c <= 0xFE0F) || c == 0xFEFF || (c >= 0xE0100 && c <= 0xE01EF)) {
    return Role::kTransparent;  // Variation selectors, and the zero width no-break space.
  }
  // In this order: currency symbols; arrows, mathematical operators, technical
  // symbols, boxes, shapes, and dingbats; supplemental punctuation; CJK symbols
  // and punctuation; vertical forms; CJK compatibility forms and small forms;
  // and the Ogham space mark.
  if ((c >= 0x20A0 && c <= 0x20CF) || (c >= 0x2190 && c <= 0x2BFF) || (c >= 0x2E00 && c <= 0x2E7F) ||
      (c >= 0x3000 && c <= 0x303F) || (c >= 0xFE10 && c <= 0xFE1F) || (c >= 0xFE30 && c <= 0xFE6F) || c == 0x1680) {
    return Role::kSeparator;
  }
  return Role::kWord;
}

TextCaser::Word TextCaser::After(Word word, Role role) noexcept {
  switch (role) {
    case Role::kWord:
      return Word::kInside;
    case Role::kSeparator:
      return Word::kOutside;
    case Role::kJoiner:
      return word == Word::kInside ? Word::kJoined : Word::kOutside;
    case Role::kTransparent:
      return word;
  }
  return word;
}

TextCaser::Cased TextCaser::Case(std::string_view text, StyleTransform transform, std::span<char> out) noexcept {
  Cased done;
  while (done.read < text.size()) {
    const core::Character character = core::CharacterAt(text, done.read);
    if (!character.good) {
      if (done.written == out.size()) {
        break;
      }
      out[done.written++] = text[done.read++];
      continue;
    }
    const std::uint32_t c = character.codePoint;
    const Role role = RoleOf(c);
    unicode::CaseMapping mapping;
    mapping.characters[0] = c;
    switch (transform) {
      case StyleTransform::kNone:
        break;
      case StyleTransform::kUppercase:
        mapping = unicode::MapCase(c, unicode::Case::kUpper);
        break;
      case StyleTransform::kLowercase:
        mapping = unicode::MapCase(c, unicode::Case::kLower);
        break;
      case StyleTransform::kCapitalize:
        if (role == Role::kWord && BeginsWord()) {
          // CSS capitalizes only a lowercase letter. MapCase() does not report
          // a letter's case, so the test is whether uppercase changes the
          // letter. The test also accepts a letter in titlecase, which then
          // maps to itself.
          const unicode::CaseMapping upper = unicode::MapCase(c, unicode::Case::kUpper);
          if (upper.count != 1 || upper.characters[0] != c) {
            mapping = unicode::MapCase(c, unicode::Case::kTitle);
          }
        }
        break;
    }
    std::array<char, 3 * core::kMostCharacterBytes> bytes{};
    std::size_t length = 0;
    for (std::size_t i = 0; i < mapping.count; ++i) {
      length += core::EncodeCharacter(mapping.characters[i],
                                      std::span(bytes).subspan(length).first<core::kMostCharacterBytes>());
    }
    if (out.size() - done.written < length) {
      break;
    }
    std::copy_n(bytes.begin(), length, out.subspan(done.written).begin());
    done.written += length;
    done.read += character.bytes;
    word_ = After(word_, role);
  }
  return done;
}

void TextCaser::Pass(std::string_view text) noexcept {
  // Reads backward to the last character that is not transparent, which
  // determines the state. If that character is a joiner, the state also depends
  // on the last such character before the joiner.
  bool joiner = false;
  std::size_t end = text.size();
  while (end > 0) {
    std::size_t start = end - 1;
    while (start > 0 && end - start < core::kMostCharacterBytes && core::ContinuesCharacter(text[start])) {
      --start;
    }
    const core::Character character = core::CharacterAt(text, start);
    if (!character.good || start + character.bytes != end) {
      --end;  // The last byte is not part of a character, so it has no effect.
      continue;
    }
    end = start;
    const Role role = RoleOf(character.codePoint);
    if (role == Role::kTransparent) {
      continue;
    }
    if (joiner) {
      word_ = role == Role::kWord ? Word::kJoined : Word::kOutside;
      return;
    }
    if (role != Role::kJoiner) {
      word_ = After(word_, role);
      return;
    }
    joiner = true;
  }
  if (joiner) {
    word_ = After(word_, Role::kJoiner);
  }
}

}  // namespace bn::epub
