#include "draw/svg_declarations.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string_view>

#include "core/text.h"

namespace bn::draw {

bool SvgCssString::Take(char c) noexcept {
  if (quote_ != 0) {
    if (escaped_) {
      escaped_ = false;
    } else if (c == '\\') {
      escaped_ = true;
    } else if (c == quote_) {
      quote_ = 0;
    }
    return true;
  }
  if (c == '"' || c == '\'') {
    quote_ = c;
    return true;
  }
  return false;
}

SvgCssComments::Found SvgCssComments::Take(char c, bool inString) noexcept {
  Found found;
  switch (place_) {
    case Place::kInside:
      if (c == '*') {
        place_ = Place::kStar;
      }
      return found;
    case Place::kStar:
      if (c == '/') {
        place_ = Place::kAfter;
      } else if (c != '*') {
        place_ = Place::kInside;
      }
      return found;
    case Place::kSlash:
      if (c == '*') {
        place_ = Place::kInside;
        return found;
      }
      found.slash = true;
      break;
    case Place::kAfter:
      found.ended = true;
      break;
    case Place::kOutside:
      break;
  }
  if (c == '/' && !inString) {
    // It may begin a comment: the next byte decides.
    place_ = Place::kSlash;
  } else {
    place_ = Place::kOutside;
    found.byte = true;
  }
  return found;
}

bool SvgDeclarationReader::Take(char c, Room& room, SvgDeclaration& read) noexcept {
  const SvgCssComments::Found found = comments_.Take(c, string_.Open());
  if (found.ended && blocks_ == 0) {
    // A comment separates two words even without whitespace. One at the end of
    // a value adds nothing to it, so it takes none of the value's room.
    if (!inValue_) {
      nameEnded_ = nameSize_ != 0;
    } else if (valueSize_ > 0 && !core::IsAsciiSpace(room[valueSize_ - 1U]) && !core::IsAsciiSpace(c) && c != ';') {
      static_cast<void>(TakeByte(' ', room, read));
    }
  }
  if (found.slash) {
    // On its own a `/` ends nothing, so there is no declaration to report.
    static_cast<void>(TakeByte('/', room, read));
  }
  return found.byte && TakeByte(c, room, read);
}

bool SvgDeclarationReader::Finish(Room& room, SvgDeclaration& read) noexcept {
  if (comments_.HoldsSlash()) {
    static_cast<void>(TakeByte('/', room, read));
  }
  const bool complete = inValue_ && End(room, read);
  BeginDeclaration();
  blocks_ = 0;
  string_ = SvgCssString();
  comments_ = SvgCssComments();
  return complete;
}

bool SvgDeclarationReader::TakeByte(char c, Room& room, SvgDeclaration& read) noexcept {
  if (blocks_ > 0) {
    if (string_.Take(c)) {
      // A brace in a string does not open or close a block.
    } else if (c == '{') {
      blocks_ = std::min<std::uint32_t>(blocks_ + 1, UINT32_MAX - 1);
    } else if (c == '}') {
      --blocks_;
    }
    return false;
  }
  if (inValue_ && string_.Take(c)) {
    // Kept as written.
  } else if (c == '{') {
    // The declaration that the block is in, or the text before the block, is
    // none that this reader supports. The next declaration follows the block.
    BeginDeclaration();
    blocks_ = 1;
    return false;
  } else if (!inValue_) {
    if (c == ':') {
      inValue_ = true;
    } else if (c == ';') {
      // A name with no value: no declaration.
      BeginDeclaration();
    } else {
      TakeNameByte(c);
    }
    return false;
  } else if (c == ';' && parentheses_ == 0) {
    return End(room, read);
  } else if (c == '(') {
    if (parentheses_ < UINT8_MAX) {
      ++parentheses_;
    }
  } else if (c == ')') {
    if (parentheses_ > 0) {
      --parentheses_;
    }
  }
  if (valueSize_ < room.size()) {
    room[valueSize_] = c;
    ++valueSize_;
  } else {
    valueTooLong_ = true;
  }
  return false;
}

void SvgDeclarationReader::TakeNameByte(char c) noexcept {
  if (core::IsAsciiSpace(c)) {
    nameEnded_ = nameSize_ != 0;
    return;
  }
  splitName_ = splitName_ || nameEnded_;
  if (nameSize_ < name_.size()) {
    name_[nameSize_] = core::AsciiLower(c);
    ++nameSize_;
  } else {
    nameTooLong_ = true;
  }
}

bool SvgDeclarationReader::End(const Room& room, SvgDeclaration& read) noexcept {
  const std::size_t nameSize = splitName_ || nameTooLong_ ? 0 : nameSize_;
  read.name = {name_.data(), nameSize};
  read.value = core::TrimAsciiSpace({room.data(), valueSize_});
  read.tooLong = nameTooLong_ || valueTooLong_;
  BeginDeclaration();
  return nameSize > 0 || read.tooLong;
}

void SvgDeclarationReader::BeginDeclaration() noexcept {
  nameSize_ = 0;
  valueSize_ = 0;
  parentheses_ = 0;
  inValue_ = false;
  nameEnded_ = false;
  splitName_ = false;
  nameTooLong_ = false;
  valueTooLong_ = false;
}

}  // namespace bn::draw
