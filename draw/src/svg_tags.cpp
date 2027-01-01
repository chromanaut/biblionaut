#include "draw/svg_tags.h"

#include <algorithm>
#include <span>

#include "core/text.h"
#include "core/utf8.h"

namespace bn::draw {

namespace {

using Kind = SvgTagToken::Kind;

// An XML name begins with a letter, `_`, `:`, or a character beyond ASCII. It
// continues with those, digits, `-`, and `.`. The code accepts every character
// beyond ASCII, although XML excludes some of them.
constexpr bool BeginsName(char c) noexcept {
  return core::IsAsciiLetter(c) || c == '_' || c == ':' || static_cast<unsigned char>(c) >= 0x80;
}
constexpr bool CarriesName(char c) noexcept { return BeginsName(c) || core::IsAsciiDigit(c) || c == '-' || c == '.'; }

// The characters after `<!` at the start of a CDATA section.
constexpr std::string_view kCDataStart = "[CDATA[";

}  // namespace

const char* SvgTagStatusName(SvgTagStatus status) noexcept {
  switch (status) {
    case SvgTagStatus::kOk:
      return "ok";
    case SvgTagStatus::kMalformed:
      return "malformed";
    case SvgTagStatus::kUnbalanced:
      return "unbalanced";
    case SvgTagStatus::kTruncated:
      return "truncated";
  }
  return "unknown";
}

std::size_t SvgTagReader::Give(Kind kind, std::string_view text, bool ofInput, std::size_t taken,
                               SvgTagToken& token) noexcept {
  token.kind = kind;
  token.text = text;
  token.ofInput = ofInput;
  offset_ += static_cast<std::uint32_t>(taken);
  return taken;
}

std::size_t SvgTagReader::Fail(SvgTagStatus status, std::size_t taken, std::size_t size) noexcept {
  status_ = status;
  errorOffset_ = offset_ + static_cast<std::uint32_t>(taken);
  offset_ += static_cast<std::uint32_t>(size);
  return size;
}

void SvgTagReader::AddToName(char c) noexcept {
  if (nameSize_ < name_.size()) {
    name_[nameSize_] = c;
    ++nameSize_;
  }
}

std::size_t SvgTagReader::Decoded() noexcept {
  const std::string_view name(entity_.data() + 1, entitySize_ - 1U);
  char one = 0;
  if (name == "amp") {
    one = '&';
  } else if (name == "lt") {
    one = '<';
  } else if (name == "gt") {
    one = '>';
  } else if (name == "quot") {
    one = '"';
  } else if (name == "apos") {
    one = '\'';
  }
  if (one != 0) {
    entity_[0] = one;
    return 1;
  }
  if (name.size() < 2 || name[0] != '#') {
    return 0;
  }

  // A numeric character reference, in decimal, or in hexadecimal after an `x`.
  const bool sixteens = name[1] == 'x' || name[1] == 'X';
  std::uint32_t character = 0;
  std::size_t digits = 0;
  for (std::size_t at = sixteens ? 2 : 1; at < name.size(); ++at) {
    const char c = name[at];
    if (sixteens ? !core::IsAsciiHexDigit(c) : !core::IsAsciiDigit(c)) {
      return 0;
    }
    character = (character * (sixteens ? 16U : 10U)) + static_cast<std::uint32_t>(core::AsciiHexValue(c));
    if (character > core::kLargestCodePoint) {
      return 0;
    }
    ++digits;
  }
  if (digits == 0 || character == 0 || !core::IsScalarValue(character)) {
    return 0;
  }

  return core::EncodeCharacter(character, std::span(entity_).first<core::kMostCharacterBytes>());
}

std::size_t SvgTagReader::Next(std::string_view bytes, SvgTagToken& token) noexcept {
  token = SvgTagToken();
  const std::size_t size = bytes.size();
  if (status_ != SvgTagStatus::kOk) {
    return size;
  }
  std::size_t at = 0;
  while (at < size) {
    const char c = bytes[at];
    switch (state_) {
      case State::kContent: {
        const std::size_t from = at;
        const std::size_t end = std::min(size, from + kLongestPiece);
        while (at < end && bytes[at] != '<' && bytes[at] != '&') {
          ++at;
        }
        if (at > from) {
          return Give(Kind::kText, {bytes.data() + from, at - from}, true, at, token);
        }
        if (c == '<') {
          tagOffset_ = offset_ + static_cast<std::uint32_t>(at);
          state_ = State::kLess;
          ++at;
        } else {
          ++at;
          back_ = State::kContent;
          entity_[0] = '&';
          entitySize_ = 1;
          state_ = State::kEntity;
        }
        break;
      }

      case State::kLess:
        if (c == '/') {
          ++at;
          nameSize_ = 0;
          state_ = State::kCloseName;
        } else if (c == '?') {
          ++at;
          matched_ = 0;
          state_ = State::kInstruction;
        } else if (c == '!') {
          ++at;
          nameSize_ = 0;
          state_ = State::kBang;
        } else if (BeginsName(c)) {
          nameSize_ = 0;
          state_ = State::kOpenName;
        } else {
          return Fail(SvgTagStatus::kMalformed, at, size);
        }
        break;

      case State::kOpenName:
        if (!CarriesName(c)) {
          state_ = State::kInTag;
          return Give(Kind::kOpen, Name(), false, at, token);
        }
        AddToName(c);
        ++at;
        break;

      case State::kInTag:
        if (core::IsXmlSpace(c)) {
          ++at;
        } else if (c == '/') {
          ++at;
          state_ = State::kEmptySlash;
        } else if (c == '>') {
          ++at;
          if (depth_ < UINT32_MAX) {
            ++depth_;
          }
          state_ = State::kContent;
          return Give(Kind::kOpened, {}, false, at, token);
        } else if (BeginsName(c)) {
          nameSize_ = 0;
          state_ = State::kAttributeName;
        } else {
          return Fail(SvgTagStatus::kMalformed, at, size);
        }
        break;

      case State::kEmptySlash:
        if (c != '>') {
          return Fail(SvgTagStatus::kMalformed, at, size);
        }
        ++at;
        state_ = State::kContent;
        token.empty = true;
        return Give(Kind::kOpened, {}, false, at, token);

      case State::kAttributeName:
        if (!CarriesName(c)) {
          state_ = State::kAfterAttributeName;
          return Give(Kind::kAttribute, Name(), false, at, token);
        }
        AddToName(c);
        ++at;
        break;

      case State::kAfterAttributeName:
        if (core::IsXmlSpace(c)) {
          ++at;
        } else if (c == '=') {
          ++at;
          state_ = State::kBeforeValue;
        } else {
          // HTML allows an attribute without a value. The tag reader accepts
          // it, and reports no value.
          state_ = State::kInTag;
        }
        break;

      case State::kBeforeValue:
        if (core::IsXmlSpace(c)) {
          ++at;
        } else if (c == '"' || c == '\'') {
          ++at;
          quote_ = c;
          state_ = State::kValue;
        } else {
          return Fail(SvgTagStatus::kMalformed, at, size);
        }
        break;

      case State::kValue: {
        const std::size_t from = at;
        const std::size_t end = std::min(size, from + kLongestPiece);
        while (at < end && bytes[at] != quote_ && bytes[at] != '&') {
          ++at;
        }
        if (at > from) {
          return Give(Kind::kValue, {bytes.data() + from, at - from}, true, at, token);
        }
        ++at;
        if (c == quote_) {
          state_ = State::kInTag;
        } else {
          back_ = State::kValue;
          entity_[0] = '&';
          entitySize_ = 1;
          state_ = State::kEntity;
        }
        break;
      }

      case State::kEntity: {
        const Kind kind = back_ == State::kValue ? Kind::kValue : Kind::kText;
        if (c == ';') {
          ++at;
          state_ = back_;
          const std::size_t length = Decoded();
          if (length > 0) {
            return Give(kind, {entity_.data(), length}, false, at, token);
          }
          ++unknownEntities_;
        } else if (entitySize_ < entity_.size() && (CarriesName(c) || c == '#')) {
          entity_[entitySize_] = c;
          ++entitySize_;
          ++at;
        } else {
          // This is not an entity, so the tag reader reports the `&` and the
          // characters after it unchanged. It then handles `c` in the state
          // before the `&`.
          state_ = back_;
          return Give(kind, {entity_.data(), entitySize_}, false, at, token);
        }
        break;
      }

      case State::kCloseName:
        if (CarriesName(c)) {
          AddToName(c);
          ++at;
        } else if (nameSize_ == 0) {
          return Fail(SvgTagStatus::kMalformed, at, size);
        } else {
          state_ = State::kAfterCloseName;
        }
        break;

      case State::kAfterCloseName:
        if (core::IsXmlSpace(c)) {
          ++at;
        } else if (c == '>') {
          if (depth_ == 0) {
            return Fail(SvgTagStatus::kUnbalanced, at, size);
          }
          ++at;
          --depth_;
          state_ = State::kContent;
          return Give(Kind::kClose, Name(), false, at, token);
        } else {
          return Fail(SvgTagStatus::kMalformed, at, size);
        }
        break;

      case State::kInstruction:
        ++at;
        if (c == '>' && matched_ == 1) {
          state_ = State::kContent;
        }
        matched_ = c == '?' ? 1 : 0;
        break;

      case State::kBang:
        // `<!--` begins a comment, and `<![CDATA[` a CDATA section. Anything
        // else is a declaration, which in a valid file can only be the document
        // type declaration.
        if (nameSize_ == 0 && c != '-' && c != '[') {
          quote_ = 0;
          nesting_ = 0;
          matched_ = 0;
          state_ = State::kDeclaration;
        } else if (nameSize_ == 0) {
          AddToName(c);
          ++at;
        } else if (name_[0] == '-') {
          if (c != '-') {
            return Fail(SvgTagStatus::kMalformed, at, size);
          }
          ++at;
          matched_ = 0;
          state_ = State::kComment;
        } else {
          if (c != kCDataStart[nameSize_]) {
            return Fail(SvgTagStatus::kMalformed, at, size);
          }
          ++at;
          ++nameSize_;
          if (nameSize_ == kCDataStart.size()) {
            matched_ = 0;
            state_ = State::kCData;
          }
        }
        break;

      case State::kComment:
        // The comment ends at `-->`. `matched_` counts the dashes just read.
        ++at;
        if (c == '>' && matched_ == 2) {
          state_ = State::kContent;
        } else if (c != '-') {
          matched_ = 0;
        } else if (matched_ < 2) {
          ++matched_;
        }
        break;

      case State::kSubsetComment:
        // The same as kComment, but returns to the document type declaration.
        ++at;
        if (c == '>' && matched_ == 2) {
          matched_ = 0;
          state_ = State::kDeclaration;
        } else if (c != '-') {
          matched_ = 0;
        } else if (matched_ < 2) {
          ++matched_;
        }
        break;

      case State::kSubsetInstruction:
        ++at;
        if (c == '>' && matched_ == 1) {
          matched_ = 0;
          state_ = State::kDeclaration;
        } else {
          matched_ = c == '?' ? 1 : 0;
        }
        break;

      case State::kCData:
        // The section ends at `]]>`. The tag reader holds back a bracket until
        // it knows whether the bracket is part of that delimiter. `matched_`
        // counts the brackets held back.
        if (matched_ == 0) {
          const std::size_t from = at;
          const std::size_t end = std::min(size, from + kLongestPiece);
          while (at < end && bytes[at] != ']') {
            ++at;
          }
          if (at > from) {
            return Give(Kind::kText, {bytes.data() + from, at - from}, true, at, token);
          }
          ++at;
          matched_ = 1;
        } else if (c == ']' && matched_ == 1) {
          ++at;
          matched_ = 2;
        } else if (c == ']') {
          // After a third bracket, the first of the three is text.
          ++at;
          entity_[0] = ']';
          return Give(Kind::kText, {entity_.data(), 1}, false, at, token);
        } else if (c == '>' && matched_ == 2) {
          ++at;
          matched_ = 0;
          state_ = State::kContent;
        } else {
          // The brackets are text. The next pass of the loop handles `c`.
          const std::size_t brackets = matched_;
          matched_ = 0;
          entity_[0] = ']';
          entity_[1] = ']';
          return Give(Kind::kText, {entity_.data(), brackets}, false, at, token);
        }
        break;

      case State::kDeclaration: {
        // The declaration ends at a `>` outside quotes and square brackets. A
        // comment or a processing instruction inside the brackets may contain
        // quotes, brackets, and `>` that mean nothing, so the tag reader must
        // recognize both. `matched_` counts the characters of `<!--` just read.
        ++at;
        if (quote_ != 0) {
          if (c == quote_) {
            quote_ = 0;
          }
          break;
        }
        const std::uint8_t opening = nesting_ > 0 ? matched_ : 0;
        matched_ = 0;
        if (opening == 1 && c == '?') {
          state_ = State::kSubsetInstruction;
        } else if (opening == 3 && c == '-') {
          state_ = State::kSubsetComment;
        } else if ((opening == 1 && c == '!') || (opening == 2 && c == '-')) {
          matched_ = static_cast<std::uint8_t>(opening + 1);
        } else if (c == '<') {
          matched_ = 1;
        } else if (c == '"' || c == '\'') {
          quote_ = c;
        } else if (c == '[') {
          if (nesting_ < UINT8_MAX) {
            ++nesting_;
          }
        } else if (c == ']') {
          if (nesting_ > 0) {
            --nesting_;
          }
        } else if (c == '>' && nesting_ == 0) {
          state_ = State::kContent;
        }
        break;
      }
    }
  }
  offset_ += static_cast<std::uint32_t>(size);
  return size;
}

SvgTagStatus SvgTagReader::Finish() noexcept {
  if (status_ == SvgTagStatus::kOk && (state_ != State::kContent || depth_ != 0)) {
    status_ = SvgTagStatus::kTruncated;
    errorOffset_ = offset_;
  }
  return status_;
}

}  // namespace bn::draw
