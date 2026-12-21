#include "epub/xml_repair.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <string_view>

#include "core/text.h"
#include "epub/html_entities.h"

namespace bn::epub {

namespace {

// The longest reference that the repairer holds while it decides what it is,
// from its "&": the longest name that HTML defines has 31 characters.
constexpr std::size_t kMostReferenceBytes = 40;
// The most white space that it holds after an empty element's ">".
constexpr std::size_t kMostHeldSpace = 48;

// HTML's elements that never have content, which a page of HTML writes with no
// end tag and no slash.
constexpr std::array<std::string_view, 18> kEmptyElements = {"area",  "base",  "basefont", "bgsound", "br",    "col",
                                                             "embed", "frame", "hr",       "img",     "input", "keygen",
                                                             "link",  "meta",  "param",    "source",  "track", "wbr"};

constexpr bool IsSpace(std::uint8_t byte) noexcept {
  return byte == ' ' || byte == '\t' || byte == '\n' || byte == '\r';
}
constexpr bool IsQuote(std::uint8_t byte) noexcept { return byte == '"' || byte == '\''; }
constexpr bool IsDigit(std::uint8_t byte) noexcept { return byte >= '0' && byte <= '9'; }
constexpr bool IsHexDigit(std::uint8_t byte) noexcept {
  return IsDigit(byte) || (byte >= 'a' && byte <= 'f') || (byte >= 'A' && byte <= 'F');
}
// What may begin a name and continue one, read as XML's markup is: every byte
// of a character beyond ASCII counts, and the parser judges those itself.
constexpr bool IsNameStart(std::uint8_t byte) noexcept {
  return (byte >= 'a' && byte <= 'z') || (byte >= 'A' && byte <= 'Z') || byte == '_' || byte == ':' || byte >= 0x80;
}
constexpr bool IsNameByte(std::uint8_t byte) noexcept {
  return IsNameStart(byte) || IsDigit(byte) || byte == '-' || byte == '.';
}
constexpr std::uint8_t Lower(std::uint8_t byte) noexcept {
  return byte >= 'A' && byte <= 'Z' ? static_cast<std::uint8_t>(byte + ('a' - 'A')) : byte;
}
// Whether XML allows character `code` in a document.
constexpr bool IsXmlCharacter(std::uint32_t code) noexcept {
  return code == 0x9 || code == 0xA || code == 0xD || (code >= 0x20 && code <= 0xD7FF) ||
         (code >= 0xE000 && code <= 0xFFFD) || (code >= 0x10000 && code <= 0x10FFFF);
}

// The length of the character in UTF-8 that `bytes` begins with, where it ends
// within `most` bytes and the repairer passes it unchanged: the rules of
// TakeByte(), all at once. 0 for any other.
std::size_t Utf8Character(const std::uint8_t* bytes, std::size_t most) noexcept {
  const std::uint8_t lead = bytes[0];
  std::size_t size = 0;
  std::uint8_t low = 0x80;
  std::uint8_t high = 0xBF;
  if (lead >= 0xC2 && lead <= 0xDF) {
    size = 2;
  } else if (lead >= 0xE0 && lead <= 0xEF) {
    size = 3;
    low = lead == 0xE0 ? std::uint8_t{0xA0} : low;
    high = lead == 0xED ? std::uint8_t{0x9F} : high;
  } else if (lead >= 0xF0 && lead <= 0xF4) {
    size = 4;
    low = lead == 0xF0 ? std::uint8_t{0x90} : low;
    high = lead == 0xF4 ? std::uint8_t{0x8F} : high;
  } else {
    return 0;
  }
  if (size > most || bytes[1] < low || bytes[1] > high) {
    return 0;
  }
  for (std::size_t at = 2; at < size; ++at) {
    if ((bytes[at] & 0xC0U) != 0x80U) {
      return 0;
    }
  }
  if (lead == 0xEF && bytes[1] == 0xBF && bytes[2] >= 0xBE) {
    return 0;  // U+FFFE or U+FFFF.
  }
  return size;
}

// The bytes that may end a run of text or of a quoted value: markup, a
// quotation mark, "]", a control character, and the bytes of characters beyond
// ASCII, which PlainRun() examines one by one.
constexpr std::array<bool, 256> kMayEndRun = [] {
  std::array<bool, 256> table{};
  for (std::size_t byte = 0; byte < table.size(); ++byte) {
    table[byte] = (byte < 0x20 && !IsSpace(static_cast<std::uint8_t>(byte))) || byte >= 0x80 || byte == '<' ||
                  byte == '&' || byte == ']' || IsQuote(static_cast<std::uint8_t>(byte));
  }
  return table;
}();

// How many of `most` bytes pass unchanged in text, or in a quoted value: whole
// characters that XML allows, up to the first `stop` (a "]" in text, the
// quotation mark in a value), "<" or "&".
std::size_t PlainRun(const std::uint8_t* bytes, std::size_t most, bool utf8, std::uint8_t stop) noexcept {
  std::size_t run = 0;
  for (;;) {
    while (run < most && !kMayEndRun[bytes[run]]) {
      ++run;
    }
    if (run == most) {
      return run;
    }
    const std::uint8_t byte = bytes[run];
    if (byte >= 0x80) {
      const std::size_t size = utf8 ? Utf8Character(bytes + run, most - run) : 1;
      if (size == 0) {
        return run;
      }
      run += size;
    } else if (byte == stop || byte == '<' || byte == '&' || byte < 0x20) {
      return run;
    } else {
      ++run;  // A quotation mark in text, or "]" or the other quotation mark in a value.
    }
  }
}

bool SameName(const std::uint8_t* one, std::size_t oneLength, const std::uint8_t* other, std::size_t otherLength,
              bool anyCase) noexcept {
  if (oneLength != otherLength) {
    return false;
  }
  for (std::size_t at = 0; at < oneLength; ++at) {
    if (anyCase ? Lower(one[at]) != Lower(other[at]) : one[at] != other[at]) {
      return false;
    }
  }
  return true;
}

bool SameName(const std::uint8_t* name, std::size_t length, std::string_view lower) noexcept {
  return SameName(name, length, core::BytesOf(lower).data(), lower.size(), true);
}

}  // namespace

void XmlRepairer::Begin(std::span<std::uint8_t> memory) noexcept {
  *this = XmlRepairer();
  if (memory.size() < kMemoryBytes) {
    // No room: the repairer offers none, and writes an empty document.
    ended_ = true;
    finished_ = true;
    return;
  }
  input_ = memory.data();
  names_ = input_ + kInputBytes;
  lengths_ = names_ + kNameBytes;
  hold_ = lengths_ + kMostOpen;
  pending_ = hold_ + kHoldBytes;
}

std::span<std::uint8_t> XmlRepairer::Room() noexcept {
  if (input_ == nullptr || ended_) {
    return {};
  }
  // What is left of the input moves to its front, so that the next piece
  // fills it up and a step can write as much as one without repairs.
  if (inAt_ > 0) {
    std::memmove(input_, input_ + inAt_, inSize_ - inAt_);
    inSize_ -= inAt_;
    inAt_ = 0;
  }
  return {input_ + inSize_, kInputBytes - inSize_};
}

void XmlRepairer::Received(std::size_t bytes) noexcept {
  if (input_ == nullptr || ended_ || inAt_ > 0 || inSize_ == kInputBytes) {
    return;
  }
  inSize_ += std::min(bytes, kInputBytes - inSize_);
  ended_ = bytes == 0;
}

bool XmlRepairer::Finished() const noexcept { return finished_ && closings_ == 0 && pendingAt_ >= pendingSize_; }

std::size_t XmlRepairer::Write(std::span<std::uint8_t> out) noexcept {
  if (input_ == nullptr) {
    return 0;
  }
  out_ = out.data();
  outSize_ = out.size();
  outAt_ = 0;
  for (;;) {
    // What it has decided to write and could not comes first.
    if (pendingAt_ < pendingSize_) {
      const std::size_t count = std::min(pendingSize_ - pendingAt_, outSize_ - outAt_);
      std::memcpy(out_ + outAt_, pending_ + pendingAt_, count);
      outAt_ += count;
      pendingAt_ += count;
      if (pendingAt_ < pendingSize_) {
        break;
      }
    }
    pendingAt_ = 0;
    pendingSize_ = 0;
    if (outAt_ == outSize_) {
      break;
    }
    if (closings_ != 0) {
      CloseTop();
      --closings_;
      continue;
    }
    if (inAt_ < inSize_) {
      // A run of bytes that pass unchanged goes straight to the output: all of
      // a document in UTF-16, and text or a quoted value without markup,
      // references or characters that XML does not allow.
      std::size_t run = 0;
      const std::size_t most = std::min(inSize_ - inAt_, outSize_ - outAt_);
      if (state_ == State::kWhole) {
        run = most;
      } else if (sequenceNeeds_ == 0 && seen_ >= 2) {
        if (state_ == State::kText && where_ == Where::kContent && run_ == 0) {
          run = PlainRun(input_ + inAt_, most, utf8_, ']');
        } else if (state_ == State::kValue) {
          run = PlainRun(input_ + inAt_, most, utf8_, quote_);
        }
      }
      if (run != 0) {
        std::memcpy(out_ + outAt_, input_ + inAt_, run);
        outAt_ += run;
        inAt_ += run;
        continue;
      }
      if (sequenceNeeds_ == 0 && seen_ >= 2 && TakeRun(most)) {
        continue;
      }
      Take(input_[inAt_]);
      ++inAt_;
      continue;
    }
    if (ended_ && !finished_) {
      EndOfDocument();
      continue;
    }
    break;
  }
  const std::size_t written = outAt_;
  out_ = nullptr;
  outSize_ = 0;
  outAt_ = 0;
  return written;
}

bool XmlRepairer::TakeRun(std::size_t most) noexcept {
  const std::uint8_t* const bytes = input_ + inAt_;
  const auto nameByte = [](std::uint8_t byte) { return byte < 0x80 && IsNameByte(byte); };
  std::size_t run = 0;
  switch (state_) {
    case State::kStartName:
      while (run < most && nameByte(bytes[run])) {
        if (nameKept_ && nameLength_ < kMostName && used_ + nameLength_ < kNameBytes) {
          names_[used_ + nameLength_] = bytes[run];
        } else {
          nameKept_ = false;
        }
        ++nameLength_;
        ++run;
      }
      break;
    case State::kAttributeName:
      while (run < most && nameByte(bytes[run])) {
        ++run;
      }
      break;
    case State::kStartSpace:
      while (run < most && IsSpace(bytes[run])) {
        ++run;
      }
      break;
    case State::kEndTag:
      // The name of an end tag, which it holds.
      if (nameLength_ == 0) {
        return false;
      }
      while (run < most && nameByte(bytes[run]) && holdSize_ + run + 1 < kHoldBytes) {
        ++run;
      }
      std::memcpy(hold_ + holdSize_, bytes, run);
      holdSize_ += run;
      nameLength_ += run;
      inAt_ += run;
      return run != 0;
    default:
      return false;
  }
  std::memcpy(out_ + outAt_, bytes, run);
  outAt_ += run;
  inAt_ += run;
  return run != 0;
}

void XmlRepairer::Take(std::uint8_t byte) noexcept {
  if (state_ == State::kWhole) {
    Emit(byte);
    return;
  }
  if (seen_ < 2) {
    // The document's first two bytes show whether it is UTF-16, as they do to
    // the parser: a byte order mark, or a zero byte of a "<" written in two
    // bytes. The repairer holds the first until the second arrives.
    if (seen_ == 0) {
      firstByte_ = byte;
      seen_ = 1;
      return;
    }
    seen_ = 2;
    if (firstByte_ == 0 || byte == 0 || (firstByte_ == 0xFF && byte == 0xFE) || (firstByte_ == 0xFE && byte == 0xFF)) {
      state_ = State::kWhole;
      Emit(firstByte_);
      Emit(byte);
      return;
    }
    TakeByte(firstByte_);
  }
  TakeByte(byte);
}

void XmlRepairer::TakeByte(std::uint8_t byte) noexcept {
  if (sequenceNeeds_ != 0) {
    // The rest of a character in UTF-8, which the bytes after the first
    // restrict as the parser does: no form longer than needed, no surrogate,
    // nothing past U+10FFFF.
    bool continues = (byte & 0xC0U) == 0x80U;
    if (continues && sequenceSize_ == 1) {
      const std::uint8_t lead = sequence_[0];
      continues = (lead != 0xE0 || byte >= 0xA0) && (lead != 0xED || byte <= 0x9F) && (lead != 0xF0 || byte >= 0x90) &&
                  (lead != 0xF4 || byte <= 0x8F);
    }
    if (continues) {
      sequence_[sequenceSize_] = byte;
      ++sequenceSize_;
      --sequenceNeeds_;
      if (sequenceNeeds_ != 0) {
        return;
      }
      const std::uint8_t size = sequenceSize_;
      sequenceSize_ = 0;
      if (size == 3 && sequence_[0] == 0xEF && sequence_[1] == 0xBF && sequence_[2] >= 0xBE) {
        Replacement();  // U+FFFE or U+FFFF.
        return;
      }
      for (std::uint8_t at = 0; at < size; ++at) {
        Token(sequence_[at]);
      }
      return;
    }
    // The character ends early, and the byte begins something else.
    sequenceNeeds_ = 0;
    sequenceSize_ = 0;
    Replacement();
  }
  if (byte < 0x80) {
    if (byte < 0x20 && byte != '\t' && byte != '\n' && byte != '\r') {
      Repaired();  // A control character, which XML does not allow: dropped.
      return;
    }
    Token(byte);
    return;
  }
  if (!utf8_) {
    Token(byte);  // ISO-8859-1, where every byte from 0x80 up is a character.
    return;
  }
  std::uint8_t needs = 0;
  if (byte >= 0xC2 && byte <= 0xDF) {
    needs = 1;
  } else if (byte >= 0xE0 && byte <= 0xEF) {
    needs = 2;
  } else if (byte >= 0xF0 && byte <= 0xF4) {
    needs = 3;
  } else {
    Replacement();
    return;
  }
  sequence_[0] = byte;
  sequenceSize_ = 1;
  sequenceNeeds_ = needs;
}

void XmlRepairer::Replacement() noexcept {
  Repaired();
  Token(0xEF);  // U+FFFD.
  Token(0xBF);
  Token(0xBD);
}

void XmlRepairer::Token(std::uint8_t byte) noexcept {
  // Each time a rule passes the byte on, the repairer is in another state, and
  // no byte passes more than a few times.
  for (int attempt = 0; attempt < 8 && !TokenStep(byte); ++attempt) {
  }
}

bool XmlRepairer::TokenStep(std::uint8_t byte) noexcept {
  switch (state_) {
    case State::kWhole:
      Emit(byte);
      return true;
    case State::kText:
      return InText(byte);
    case State::kOpen:
      return InOpen(byte);
    case State::kBang:
    case State::kBangDash:
    case State::kCdataStart:
    case State::kComment:
    case State::kCdata:
    case State::kInstruction:
    case State::kDeclaration:
    case State::kDeclarationString:
    case State::kSubset:
      return InMarkup(byte);
    case State::kStartName:
    case State::kStartSpace:
    case State::kStartSlash:
    case State::kAttributeName:
    case State::kAfterAttributeName:
    case State::kAfterEquals:
    case State::kValue:
    case State::kAfterValue:
    case State::kUnquoted:
    case State::kUnquotedSlash:
      return InTag(byte);
    case State::kEmptyHeld:
      if (IsSpace(byte) && emptyTail_ < kMostHeldSpace) {
        Hold(byte);
        ++emptyTail_;
        return true;
      }
      if (byte == '<') {
        Hold(byte);
        state_ = State::kOpen;
        return true;
      }
      CloseEmpty();
      state_ = State::kText;
      return false;
    case State::kEndTag:
    case State::kEndTagSpace:
    case State::kEndTagPassed:
      return InEndTag(byte);
    case State::kReference:
    case State::kLongNumber:
      return InReference(byte);
  }
  return true;
}

bool XmlRepairer::InText(std::uint8_t byte) noexcept {
  if (where_ == Where::kJunk) {
    return true;  // Dropped.
  }
  if (byte == '<') {
    Hold(byte);
    state_ = State::kOpen;
    return true;
  }
  if (where_ == Where::kContent) {
    if (byte == '&') {
      run_ = 0;  // "]]" and a reference after it make no "]]>".
      Hold(byte);
      resume_ = State::kText;
      state_ = State::kReference;
      return true;
    }
    if (byte == ']') {
      run_ = run_ < 2 ? static_cast<std::uint8_t>(run_ + 1) : run_;
      Emit(byte);
      return true;
    }
    if (byte == '>' && run_ >= 2) {
      Repaired();  // "]]>", which text may not have.
      Emit("&gt;");
      run_ = 0;
      return true;
    }
    run_ = 0;
    Emit(byte);
    return true;
  }
  if (where_ == Where::kEpilog && !IsSpace(byte)) {
    Repaired();  // Text after the root element: it and all that follows are dropped.
    where_ = Where::kJunk;
    return true;
  }
  Emit(byte);
  return true;
}

bool XmlRepairer::InOpen(std::uint8_t byte) noexcept {
  if (byte == '/') {
    Hold(byte);
    state_ = State::kEndTag;
    nameLength_ = 0;
    return true;
  }
  // Anything but an end tag after an empty element's ">": the element has no
  // end tag.
  if (emptyHeld_) {
    CloseEmpty();
  }
  holdSize_ = 0;
  run_ = 0;
  if (byte == '!' || byte == '?') {
    // A comment or a processing instruction, which may follow the root; or the
    // XML declaration, whose encoding the repairer reads.
    declaration_ = byte == '?' && firstToken_;
    firstToken_ = false;
    Emit('<');
    Emit(byte);
    state_ = byte == '?' ? State::kInstruction : State::kBang;
    return true;
  }
  if (IsNameStart(byte)) {
    if (where_ == Where::kEpilog) {
      Repaired();  // A second root element: dropped, with all that follows.
      where_ = Where::kJunk;
      state_ = State::kText;
      return true;
    }
    firstToken_ = false;
    Emit('<');
    Emit(byte);
    nameLength_ = 0;
    nameKept_ = kept_ == depth_ && kept_ < kMostOpen;
    state_ = State::kStartName;
    if (nameKept_ && used_ < kNameBytes) {
      names_[used_] = byte;
    } else {
      nameKept_ = false;
    }
    nameLength_ = 1;
    return true;
  }
  // A "<" that begins nothing.
  Repaired();
  state_ = State::kText;
  if (where_ == Where::kEpilog) {
    where_ = Where::kJunk;
    return true;
  }
  Emit("&lt;");
  return false;
}

bool XmlRepairer::InMarkup(std::uint8_t byte) noexcept {
  switch (state_) {
    case State::kBang:
      Emit(byte);
      if (byte == '-') {
        state_ = State::kBangDash;
      } else if (byte == '[') {
        state_ = State::kCdataStart;
        run_ = 0;
      } else {
        // A DOCTYPE, before the root, or another declaration.
        doctypePart_ = 0;
        inDoctype_ = byte == 'D' && where_ == Where::kProlog;
        quote_ = 0;
        state_ = State::kDeclaration;
      }
      return true;

    case State::kBangDash:
      Emit(byte);
      if (byte == '-') {
        dash_ = false;
        dashHeld_ = false;
        state_ = State::kComment;
      } else {
        state_ = State::kDeclaration;
      }
      return true;

    case State::kCdataStart: {
      constexpr std::string_view kCdata = "CDATA[";
      Emit(byte);
      if (byte != static_cast<std::uint8_t>(kCdata[run_])) {
        state_ = State::kDeclaration;
      } else if (++run_ == kCdata.size()) {
        state_ = State::kCdata;
        run_ = 0;
      }
      return true;
    }

    case State::kComment:
      if (dashHeld_) {
        dashHeld_ = false;
        if (byte == '>') {
          Emit("->");
          dash_ = false;
          state_ = State::kText;
          return true;
        }
        Repaired();  // Two dashes, which a comment may not have: a space goes between them.
        Emit(" -");
        dash_ = true;
        return false;
      }
      if (byte == '-' && dash_) {
        dashHeld_ = true;
        return true;
      }
      dash_ = byte == '-';
      Emit(byte);
      return true;

    case State::kCdata:
      Emit(byte);
      if (byte == ']') {
        run_ = run_ < 2 ? static_cast<std::uint8_t>(run_ + 1) : run_;
      } else {
        if (byte == '>' && run_ >= 2) {
          state_ = State::kText;
        }
        run_ = 0;
      }
      return true;

    case State::kInstruction:
      Emit(byte);
      // The repairer examines the declaration a field at a time, without its
      // white space, so that the encoding has the whole hold even after a
      // version longer than the hold. It writes the declaration as it is.
      if (declaration_) {
        if (quote_ == 0 && IsQuote(byte)) {
          quote_ = byte;
        } else if (quote_ != 0 && byte == quote_) {
          // Of the encodings that the parser reads, only ISO-8859-1 writes
          // characters beyond ASCII in single bytes. A document in UTF-16
          // never reaches here.
          if (SameName(hold_, holdSize_, "encoding=iso-8859-1")) {
            utf8_ = false;
          }
          declaration_ = core::TextOf({hold_, holdSize_}).starts_with("xmlversion=");
          holdSize_ = 0;
          quote_ = 0;
        } else if (!IsSpace(byte) && holdSize_ < kHoldBytes) {
          Hold(byte);
        }
      }
      if (byte == '>' && run_ == 1) {
        declaration_ = false;
        quote_ = 0;
        holdSize_ = 0;
        state_ = State::kText;
        run_ = 0;
        return true;
      }
      run_ = byte == '?' ? 1 : 0;
      return true;

    case State::kDeclaration:
      Emit(byte);
      if (IsQuote(byte)) {
        quote_ = byte;
        state_ = State::kDeclarationString;
        return true;
      }
      if (inDoctype_ && !inSubset_) {
        // `<!DOCTYPE name`, then an external identifier, which begins with
        // SYSTEM or PUBLIC, or an internal subset, or neither.
        if (doctypePart_ == 0 && IsSpace(byte)) {
          doctypePart_ = 1;
        } else if (doctypePart_ == 1 && !IsSpace(byte)) {
          doctypePart_ = 2;
        } else if (doctypePart_ == 2 && IsSpace(byte)) {
          doctypePart_ = 3;
        } else if (doctypePart_ == 3 && !IsSpace(byte)) {
          external_ = byte == 'S' || byte == 'P';
          doctypePart_ = 4;
        }
        if (byte == '[') {
          subset_ = true;
          state_ = State::kSubset;
          run_ = 0;
          return true;
        }
      }
      if (byte == '>') {
        // A declaration inside the internal subset returns to it.
        state_ = inSubset_ ? State::kSubset : State::kText;
        if (!inSubset_) {
          inDoctype_ = false;
        }
        run_ = 0;
      }
      return true;

    case State::kDeclarationString:
      Emit(byte);
      if (byte == quote_) {
        quote_ = 0;
        state_ = State::kDeclaration;
      }
      return true;

    case State::kSubset:
      // Between the declarations of the internal subset: a comment, which can
      // hold anything; a declaration, with its strings; a processing
      // instruction; or the "]" that ends the subset.
      Emit(byte);
      if (subsetComment_) {
        if (byte == '>' && run_ >= 2) {
          subsetComment_ = false;
        }
        run_ = byte == '-' ? static_cast<std::uint8_t>(std::min(run_ + 1, 2)) : std::uint8_t{0};
        return true;
      }
      if (subsetInstruction_) {
        if (byte == '>' && run_ == 1) {
          subsetInstruction_ = false;
        }
        run_ = byte == '?' ? std::uint8_t{1} : std::uint8_t{0};
        return true;
      }
      // "<!--" so far: 0 nothing, 1 "<", 2 "<!", 3 "<!-".
      if (subsetOpen_ == 3 && byte == '-') {
        subsetOpen_ = 0;
        subsetComment_ = true;
        run_ = 0;
        return true;
      }
      if (subsetOpen_ == 1 && byte == '?') {
        subsetOpen_ = 0;
        subsetInstruction_ = true;
        run_ = 0;
        return true;
      }
      if (subsetOpen_ == 1 && byte == '!') {
        subsetOpen_ = 2;
        return true;
      }
      if (subsetOpen_ == 2 && byte == '-') {
        subsetOpen_ = 3;
        return true;
      }
      if (subsetOpen_ >= 2) {
        // A declaration of the subset, which ends at its ">".
        subsetOpen_ = 0;
        inSubset_ = true;
        quote_ = IsQuote(byte) ? byte : std::uint8_t{0};
        state_ = quote_ != 0 ? State::kDeclarationString : State::kDeclaration;
        return true;
      }
      subsetOpen_ = byte == '<' ? 1 : 0;
      if (byte == ']') {
        // The subset ends, and the DOCTYPE ends at its ">".
        inSubset_ = false;
        state_ = State::kDeclaration;
      }
      return true;

    default:
      return true;
  }
}

bool XmlRepairer::InTag(std::uint8_t byte) noexcept {
  switch (state_) {
    case State::kStartName:
      if (IsSpace(byte)) {
        Emit(byte);
        state_ = State::kStartSpace;
        return true;
      }
      if (byte == '>') {
        EndStartTag(false);
        return true;
      }
      if (byte == '/') {
        state_ = State::kStartSlash;  // Held until the ">".
        return true;
      }
      Emit(byte);
      if (nameKept_ && nameLength_ < kMostName && used_ + nameLength_ < kNameBytes) {
        names_[used_ + nameLength_] = byte;
      } else {
        nameKept_ = false;
      }
      ++nameLength_;
      return true;

    case State::kStartSpace:
      if (IsSpace(byte)) {
        Emit(byte);
        return true;
      }
      if (byte == '>') {
        EndStartTag(false);
        return true;
      }
      if (byte == '/') {
        state_ = State::kStartSlash;
        return true;
      }
      Emit(byte);
      if (IsNameStart(byte)) {
        state_ = State::kAttributeName;
      }
      return true;

    case State::kStartSlash:
      if (byte == '>') {
        Emit("/>");
        EndStartTag(true);
        return true;
      }
      Repaired();  // A "/" that does not end the tag: dropped.
      state_ = State::kStartSpace;
      return false;

    case State::kAttributeName:
      if (byte == '=') {
        Emit(byte);
        state_ = State::kAfterEquals;
        return true;
      }
      if (IsSpace(byte)) {
        Emit(byte);
        state_ = State::kAfterAttributeName;
        return true;
      }
      if (byte == '>' || byte == '/') {
        Repaired();  // An attribute with no value: an empty one.
        Emit("=\"\"");
        state_ = State::kStartSpace;
        return false;
      }
      Emit(byte);
      return true;

    case State::kAfterAttributeName:
      if (IsSpace(byte)) {
        Emit(byte);
        return true;
      }
      if (byte == '=') {
        Emit(byte);
        state_ = State::kAfterEquals;
        return true;
      }
      // An attribute with no value: an empty one, and a space before the next.
      Repaired();
      Emit(IsNameStart(byte) ? "=\"\" " : "=\"\"");
      state_ = State::kStartSpace;
      return false;

    case State::kAfterEquals:
      if (IsSpace(byte)) {
        Emit(byte);
        return true;
      }
      if (IsQuote(byte)) {
        Emit(byte);
        quote_ = byte;
        state_ = State::kValue;
        return true;
      }
      Repaired();  // A value without quotation marks: they are added.
      if (byte == '>') {
        Emit("\"\"");
        state_ = State::kStartSpace;
        return false;
      }
      Emit('"');
      state_ = State::kUnquoted;
      return false;

    case State::kValue:
      if (byte == quote_) {
        Emit(byte);
        quote_ = 0;
        state_ = State::kAfterValue;
        return true;
      }
      if (byte == '<') {
        Repaired();
        Emit("&lt;");
        return true;
      }
      if (byte == '&') {
        Hold(byte);
        resume_ = State::kValue;
        state_ = State::kReference;
        return true;
      }
      Emit(byte);
      return true;

    case State::kAfterValue:
      state_ = State::kStartSpace;
      if (!IsSpace(byte) && byte != '>' && byte != '/') {
        Repaired();  // No space before the next attribute.
        Emit(' ');
      }
      return false;

    case State::kUnquotedSlash:
      if (byte == '>') {
        Emit("\"/>");
        EndStartTag(true);
        return true;
      }
      Emit('/');  // Part of the value, as in a file's path.
      state_ = State::kUnquoted;
      return false;

    case State::kUnquoted:
      if (byte == '/') {
        state_ = State::kUnquotedSlash;
        return true;
      }
      if (IsSpace(byte) || byte == '>') {
        Emit('"');
        state_ = State::kStartSpace;
        return false;
      }
      if (byte == '"') {
        Emit("&quot;");
        return true;
      }
      if (byte == '<') {
        Emit("&lt;");
        return true;
      }
      if (byte == '&') {
        Hold(byte);
        resume_ = State::kUnquoted;
        state_ = State::kReference;
        return true;
      }
      Emit(byte);
      return true;

    default:
      return true;
  }
}

void XmlRepairer::EndStartTag(bool empty) noexcept {
  state_ = State::kText;
  run_ = 0;
  if (empty) {
    // `<name/>`, written whole. A root element written so is the whole
    // document.
    if (where_ == Where::kProlog) {
      where_ = Where::kEpilog;
    }
    return;
  }
  const bool keep = nameKept_ && kept_ == depth_ && kept_ < kMostOpen;
  if (keep) {
    lengths_[kept_] = static_cast<std::uint8_t>(nameLength_);
    used_ += nameLength_;
    ++kept_;
  }
  ++depth_;
  where_ = Where::kContent;
  if (keep && IsEmptyElement()) {
    // HTML's empty element: the repairer holds the ">" until it sees whether
    // an end tag follows.
    emptyHeld_ = true;
    holdSize_ = 0;
    Hold('>');
    emptyTail_ = 1;
    state_ = State::kEmptyHeld;
    return;
  }
  Emit('>');
}

bool XmlRepairer::IsEmptyElement() const noexcept {
  const std::size_t length = lengths_[kept_ - 1];
  const std::uint8_t* const name = names_ + used_ - length;
  return std::ranges::any_of(kEmptyElements, [&](std::string_view empty) { return SameName(name, length, empty); });
}

void XmlRepairer::CloseEmpty() noexcept {
  Repaired();
  Emit("/>");
  for (std::size_t at = 1; at < emptyTail_; ++at) {
    Emit(hold_[at]);
  }
  Pop();
  // Whatever the repairer holds after the white space stays held.
  std::memmove(hold_, hold_ + emptyTail_, holdSize_ - emptyTail_);
  holdSize_ -= emptyTail_;
  emptyHeld_ = false;
  emptyTail_ = 0;
}

bool XmlRepairer::InEndTag(std::uint8_t byte) noexcept {
  if (state_ == State::kEndTagPassed) {
    Emit(byte);
    if (byte == '>') {
      // An end tag too long to compare with the open elements' names: it
      // passes, and closes the innermost.
      Pop();
      state_ = State::kText;
      run_ = 0;
    }
    return true;
  }
  if (state_ == State::kEndTag) {
    if (nameLength_ == 0) {
      if (IsNameStart(byte)) {
        Hold(byte);
        nameLength_ = 1;
        return true;
      }
      NotEndTag();
      return false;
    }
    if (IsNameByte(byte)) {
      if (holdSize_ + 1 >= kHoldBytes) {
        if (emptyHeld_) {
          CloseEmpty();
        }
        EmitHeld(0);
        holdSize_ = 0;
        state_ = State::kEndTagPassed;
        return false;
      }
      Hold(byte);
      ++nameLength_;
      return true;
    }
  }
  if (IsSpace(byte)) {
    if (holdSize_ + 1 >= kHoldBytes) {
      // The name is whole. The empty element's own end tag passes with the
      // element, and its ">" closes the element.
      if (emptyHeld_ && !EndsTopElement()) {
        CloseEmpty();
      }
      // An end tag that does not close the innermost element is resolved at
      // its ">", as a shorter one is: for example, one after a `<br>` that the
      // repairer closed because the white space after it filled the hold.
      // The repairer keeps the name, and drops the white space that has no
      // room.
      if (depth_ == kept_ && (kept_ == 0 || !EndsTopElement())) {
        state_ = State::kEndTagSpace;
        return true;
      }
      emptyHeld_ = false;
      emptyTail_ = 0;
      EmitHeld(0);
      holdSize_ = 0;
      state_ = State::kEndTagPassed;
      return false;
    }
    Hold(byte);
    state_ = State::kEndTagSpace;
    return true;
  }
  if (byte == '>') {
    Hold(byte);
    ResolveEndTag();
    return true;
  }
  NotEndTag();
  return false;
}

void XmlRepairer::NotEndTag() noexcept {
  // "</" and what follows is no end tag: it is text.
  if (emptyHeld_) {
    CloseEmpty();
  }
  Repaired();
  state_ = State::kText;
  run_ = 0;
  if (where_ == Where::kEpilog) {
    where_ = Where::kJunk;
  } else if (where_ != Where::kJunk) {
    Emit("&lt;");
    EmitHeld(1);
  }
  holdSize_ = 0;
}

bool XmlRepairer::EndsTopElement() const noexcept {
  const std::size_t top = lengths_[kept_ - 1];
  return SameName(hold_ + emptyTail_ + 2, nameLength_, names_ + used_ - top, top, false);
}

void XmlRepairer::ResolveEndTag() noexcept {
  state_ = State::kText;
  run_ = 0;
  if (emptyHeld_) {
    if (EndsTopElement()) {
      // The empty element's own end tag: written whole, as it was.
      EmitHeld(0);
      holdSize_ = 0;
      emptyHeld_ = false;
      emptyTail_ = 0;
      Pop();
      return;
    }
    CloseEmpty();
  }
  const std::uint8_t* const name = hold_ + 2;
  if (where_ != Where::kContent || depth_ == 0) {
    Repaired();  // An end tag outside the root element: dropped.
    if (where_ == Where::kEpilog) {
      where_ = Where::kJunk;
    }
    holdSize_ = 0;
    return;
  }
  if (depth_ > kept_) {
    // The innermost element's name was not kept: the end tag passes.
    EmitHeld(0);
    holdSize_ = 0;
    Pop();
    return;
  }
  if (EndsTopElement()) {
    EmitHeld(0);
    holdSize_ = 0;
    Pop();
    return;
  }
  // Closed out of turn: the nearest open element of that name, written as it
  // is, or else in other cases of its letters, closes with the elements inside
  // it. With none, the end tag is dropped.
  holdSize_ = 0;
  Repaired();
  for (const bool anyCase : {false, true}) {
    std::size_t offset = used_;
    for (std::size_t level = kept_; level-- > 0;) {
      offset -= lengths_[level];
      if (SameName(name, nameLength_, names_ + offset, lengths_[level], anyCase)) {
        closings_ = kept_ - level;
        return;
      }
    }
  }
}

bool XmlRepairer::InReference(std::uint8_t byte) noexcept {
  // `hold_` holds "&" and what follows it so far.
  if (holdSize_ == 1) {
    if (byte == '#' || IsNameStart(byte)) {
      Hold(byte);
      return true;
    }
    NotReference();
    return false;
  }
  if (hold_[1] == '#') {
    const bool hex = holdSize_ >= 3 && (hold_[2] == 'x' || hold_[2] == 'X');
    if (holdSize_ == 2 && (byte == 'x' || byte == 'X')) {
      Hold(byte);
      return true;
    }
    const std::size_t first = hex ? 3U : 2U;
    if (byte == ';' && holdSize_ > first) {
      EndNumber();
      return true;
    }
    if (hex ? IsHexDigit(byte) : IsDigit(byte)) {
      if (holdSize_ == kMostReferenceBytes) {
        // Only leading zeros make a number this long a character's. The
        // repairer writes them in batches and holds the digits after them,
        // which EndNumber() checks. Once those fill the hold, the number is
        // too big for any character, and the repairer drops the digits that
        // follow.
        if (hold_[first] != '0') {
          return true;
        }
        if (state_ != State::kLongNumber) {
          if (hex && hold_[2] == 'X') {
            Repaired();
          }
          Emit(hex ? "&#x" : "&#");
          state_ = State::kLongNumber;
        }
        std::size_t at = first;
        while (at < holdSize_ && hold_[at] == '0') {
          Emit('0');
          ++at;
        }
        std::memmove(hold_ + first, hold_ + at, holdSize_ - at);
        holdSize_ -= at - first;
      }
      Hold(byte);
      return true;
    }
    NotReference();
    return false;
  }
  if (byte == ';') {
    const std::string_view name = core::TextOf({hold_ + 1, holdSize_ - 1});
    const bool known = name == "amp" || name == "lt" || name == "gt" || name == "quot" || name == "apos";
    if (known || external_ || subset_) {
      // The parser reads it: a name that every document has, or one that a
      // DTD may define.
      EmitHeld(0);
      Emit(';');
    } else if (const std::uint32_t code = HtmlEntity(name); code != 0) {
      Repaired();
      std::array<char, 12> number{};
      std::size_t length = 0;
      for (std::uint32_t rest = code; rest != 0 || length == 0; rest /= 10) {
        number[length] = static_cast<char>('0' + (rest % 10));
        ++length;
      }
      Emit("&#");
      while (length > 0) {
        --length;
        Emit(static_cast<std::uint8_t>(number[length]));
      }
      Emit(';');
    } else {
      Repaired();  // A name that HTML does not define: written as text.
      Emit("&amp;");
      EmitHeld(1);
      Emit(';');
    }
    holdSize_ = 0;
    state_ = resume_;
    return true;
  }
  if (IsNameByte(byte)) {
    if (holdSize_ < kMostReferenceBytes) {
      Hold(byte);
      return true;
    }
    if (external_ || subset_) {
      // A DTD can declare a name longer than any of HTML's: the repairer
      // writes what it holds, and the rest of the name and its ";" pass as
      // text.
      EmitHeld(0);
      holdSize_ = 0;
      state_ = resume_;
      return false;
    }
  }
  NotReference();
  return false;
}

void XmlRepairer::EndNumber() noexcept {
  const bool hex = hold_[2] == 'x' || hold_[2] == 'X';
  const std::size_t first = hex ? 3U : 2U;
  std::uint32_t code = 0;
  for (std::size_t at = first; at < holdSize_; ++at) {
    const std::uint8_t digit = hold_[at];
    const std::uint32_t value = IsDigit(digit) ? digit - '0' : static_cast<std::uint32_t>(Lower(digit) - 'a' + 10);
    code = std::min<std::uint32_t>((code * (hex ? 16 : 10)) + value, 0x110000);
  }
  if (!IsXmlCharacter(code)) {
    Repaired();
    if (state_ == State::kLongNumber) {
      Emit(hex ? "FFFD;" : "65533;");
    } else {
      Emit("&#xFFFD;");
    }
  } else {
    if (state_ != State::kLongNumber) {
      if (hex && hold_[2] == 'X') {
        Repaired();  // XML writes the x in lowercase.
      }
      Emit(hex ? "&#x" : "&#");
    }
    EmitHeld(first);
    Emit(';');
  }
  holdSize_ = 0;
  state_ = resume_;
}

void XmlRepairer::NotReference() noexcept {
  Repaired();
  // The repairer adds the ";" that a number with a digit lacks. EndNumber()
  // checks the value, even after the repairer has written leading zeros.
  const std::size_t first = holdSize_ > 2 && (hold_[2] == 'x' || hold_[2] == 'X') ? 3U : 2U;
  if (holdSize_ > first && hold_[1] == '#') {
    EndNumber();
    return;
  }
  // A bare "&#" or "&#x" stays text, as does a name without its ";".
  Emit("&amp;");
  EmitHeld(1);
  holdSize_ = 0;
  state_ = resume_;
}

void XmlRepairer::EndOfDocument() noexcept {
  finished_ = true;
  if (state_ == State::kWhole) {
    return;
  }
  if (seen_ == 1) {
    seen_ = 2;
    TakeByte(firstByte_);  // A document of one byte.
  }
  if (sequenceNeeds_ != 0) {
    sequenceNeeds_ = 0;
    sequenceSize_ = 0;
    Replacement();
  }
  // What the document left unfinished at its end.
  switch (state_) {
    case State::kOpen:
      if (emptyHeld_) {
        CloseEmpty();
      }
      holdSize_ = 0;
      state_ = State::kText;
      if (where_ == Where::kContent) {
        Repaired();
        Emit("&lt;");
      } else if (where_ == Where::kProlog) {
        Emit('<');  // Nothing that the repairer can mend.
      }
      break;
    case State::kEndTag:
    case State::kEndTagSpace:
      NotEndTag();
      break;
    case State::kUnquotedSlash:
      Emit('/');
      break;
    case State::kReference:
    case State::kLongNumber:
      NotReference();
      break;
    case State::kEmptyHeld:
      CloseEmpty();
      state_ = State::kText;
      break;
    case State::kComment:
      Repaired();
      Emit(dash_ || dashHeld_ ? " -->" : "-->");
      state_ = State::kText;
      break;
    case State::kCdata:
      Repaired();
      Emit("]]>");
      state_ = State::kText;
      break;
    case State::kInstruction:
      Repaired();
      Emit(run_ == 1 ? ">" : "?>");
      state_ = State::kText;
      break;
    default:
      break;
  }
  // The elements still open, where the repairer kept all of their names.
  if (state_ == State::kText && where_ == Where::kContent && depth_ == kept_) {
    repairs_ += static_cast<std::uint32_t>(depth_);
    closings_ = depth_;
  }
}

void XmlRepairer::Pop() noexcept {
  if (depth_ == 0) {
    return;
  }
  if (kept_ == depth_) {
    --kept_;
    used_ -= lengths_[kept_];
  }
  --depth_;
  if (depth_ == 0) {
    where_ = Where::kEpilog;
  }
}

void XmlRepairer::CloseTop() noexcept {
  if (kept_ == 0 || kept_ != depth_) {
    return;
  }
  const std::size_t length = lengths_[kept_ - 1];
  Emit("</");
  for (std::size_t at = used_ - length; at < used_; ++at) {
    Emit(names_[at]);
  }
  Emit('>');
  Pop();
}

void XmlRepairer::Emit(std::uint8_t byte) noexcept {
  // Nothing waits, so the byte goes where the caller reads it.
  if (pendingSize_ == 0 && outAt_ < outSize_) {
    out_[outAt_] = byte;
    ++outAt_;
    return;
  }
  if (pending_ != nullptr && pendingSize_ < kPendingBytes) {
    pending_[pendingSize_] = byte;
    ++pendingSize_;
  }
}

void XmlRepairer::Emit(const char* text) noexcept {
  for (; *text != '\0'; ++text) {
    Emit(static_cast<std::uint8_t>(*text));
  }
}

void XmlRepairer::EmitHeld(std::size_t from) noexcept {
  for (std::size_t at = from; at < holdSize_; ++at) {
    Emit(hold_[at]);
  }
}

}  // namespace bn::epub
