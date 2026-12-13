#include "epub/xml_token_limit.h"

#include <algorithm>
#include <cstring>

#include "core/text.h"
#include "core/utf8.h"

namespace bn::epub {

namespace {

// The longest reference that the limiter keeps whole past the limit, counted
// from its "&". The longest name that HTML defines has 31 characters.
constexpr std::uint8_t kMostReferenceBytes = 40;

// The values of a count of one byte, typed so that no compiler warns of a narrowing.
constexpr std::uint8_t kNone = 0;
constexpr std::uint8_t kOne = 1;

constexpr bool IsQuote(std::uint8_t byte) noexcept { return byte == '"' || byte == '\''; }

}  // namespace

void XmlTokenLimiter::Begin(std::size_t mostTokenBytes) noexcept {
  *this = XmlTokenLimiter();
  mostTokenBytes_ = std::max(mostTokenBytes, kLeastTokenBytes);
  mostValueBytes_ = mostTokenBytes_ / 3;
}

std::size_t XmlTokenLimiter::Shorten(std::span<std::uint8_t> piece) noexcept {
  std::uint8_t* const bytes = piece.data();
  const std::size_t size = piece.size();
  std::size_t in = 0;
  std::size_t out = 0;
  while (in < size) {
    if (seen_ < 2) {
      // The document's first two bytes show whether it is UTF-16: they are a
      // byte order mark, or one of them is the zero byte of a "<" written
      // in two bytes. The limiter removes nothing from the first two bytes
      // of any document.
      if (seen_ == 0) {
        firstByte_ = bytes[in];
      } else if (firstByte_ == 0 || bytes[in] == 0 || (firstByte_ == 0xFF && bytes[in] == 0xFE) ||
                 (firstByte_ == 0xFE && bytes[in] == 0xFF)) {
        state_ = State::kWhole;
      }
      ++seen_;
    } else if (const std::size_t run = TakePlain(piece.subspan(in)); run > 0) {
      if (out != in) {
        std::memmove(bytes + out, bytes + in, run);
      }
      out += run;
      in += run;
      continue;
    }
    if (state_ == State::kWhole) {
      return size;
    }
    std::uint8_t byte = bytes[in];
    ++in;
    if (Take(byte)) {
      bytes[out] = byte;
      ++out;
    }
  }
  return out;
}

namespace {

// How many bytes come before the first `mark` in `bytes`: all of them if it
// has none.
std::size_t Before(std::span<const std::uint8_t> bytes, char mark) noexcept {
  const void* const found = std::memchr(bytes.data(), mark, bytes.size());
  return found != nullptr ? static_cast<std::size_t>(static_cast<const std::uint8_t*>(found) - bytes.data())
                          : bytes.size();
}

}  // namespace

std::size_t XmlTokenLimiter::TakePlain(std::span<const std::uint8_t> bytes) noexcept {
  std::size_t run = 0;
  switch (state_) {
    case State::kText:
      // Text, and each tag that is whole in these bytes and short.
      run = Before(bytes, '<');
      while (run < bytes.size()) {
        const std::size_t tag = WholeTag(bytes.subspan(run));
        if (tag == 0) {
          break;
        }
        first_ = false;
        run += tag;
        run += Before(bytes.subspan(run), '<');
      }
      return run;

    case State::kCdata:
      return run_ == 0 ? Before(bytes, ']') : 0;

    case State::kTagName:
    case State::kTagAttribute:
      // A name, which the limiter keeps at any length.
      while (run < bytes.size() && bytes[run] != '>' && !core::IsXmlSpace(static_cast<char>(bytes[run])) &&
             !IsQuote(bytes[run])) {
        ++run;
      }
      tokenBytes_ = std::min(mostTokenBytes_, tokenBytes_ + run);
      return run;

    case State::kValue: {
      // Up to either limit, and outside a reference.
      if (inReference_ || AtLimit() || valueBytes_ >= mostValueBytes_) {
        return 0;
      }
      const std::size_t room = std::min({bytes.size(), mostTokenBytes_ - tokenBytes_, mostValueBytes_ - valueBytes_});
      while (run < room && bytes[run] != quote_ && bytes[run] != '&') {
        ++run;
      }
      tokenBytes_ += run;
      valueBytes_ += run;
      return run;
    }

    case State::kComment:
    case State::kInstruction:
      // Up to the limit, and up to a byte that may begin the token's end.
      if (run_ != 0 || AtLimit()) {
        return 0;
      }
      run = Before(bytes.first(std::min(bytes.size(), mostTokenBytes_ - tokenBytes_)),
                   state_ == State::kComment ? '-' : '?');
      tokenBytes_ += run;
      return run;

    default:
      return 0;
  }
}

std::size_t XmlTokenLimiter::WholeTag(std::span<const std::uint8_t> bytes) const noexcept {
  // A tag shorter than the limit of a value has no value that long, and is
  // shorter than the limit of a tag. Take() would keep every byte of it.
  if (bytes.size() < 2 || bytes[1] == '!' || bytes[1] == '?') {
    return 0;
  }
  const std::size_t most = std::min(bytes.size(), mostValueBytes_);
  std::uint8_t quote = 0;
  for (std::size_t at = 1; at < most; ++at) {
    const std::uint8_t byte = bytes[at];
    if (quote != 0) {
      quote = byte == quote ? 0 : quote;
    } else if (IsQuote(byte)) {
      quote = byte;
    } else if (byte == '>') {
      return at + 1;
    }
  }
  return 0;
}

// Take() keeps at most one byte for each byte it takes, so Shorten() can
// work in place. To end a token that it has cut, the limiter therefore
// replaces bytes that it would have removed: the first one or two after the
// cut become the "--" of a comment's end or the "?" of an instruction's, and
// the ">" is the token's own.
bool XmlTokenLimiter::Take(std::uint8_t& byte) noexcept {
  switch (state_) {
    case State::kWhole:
      return true;

    case State::kText:
    case State::kSubset:
      if (byte == '<') {
        state_ = State::kOpen;
        tokenBytes_ = 1;
        cut_ = false;
        tail_ = 0;
      } else if (byte == ']' && state_ == State::kSubset) {
        // The subset has ended: what follows is the end of the DOCTYPE.
        inSubset_ = false;
        state_ = State::kDeclaration;
      }
      return true;

    case State::kOpen:
      run_ = 0;
      // The XML declaration, where a document has one, is its first token.
      whole_ = first_ && byte == '?';
      first_ = false;
      if (byte == '!') {
        state_ = State::kBang;
        return Keep();
      }
      if (byte == '?') {
        state_ = State::kInstruction;
        return Keep();
      }
      // A tag, whose name this byte begins.
      state_ = State::kTagName;
      [[fallthrough]];

    case State::kTagName:
      if (byte == '>') {
        End();
      } else if (core::IsXmlSpace(static_cast<char>(byte))) {
        state_ = State::kTagSpace;
      } else if (IsQuote(byte)) {
        BeginValue(byte);
      }
      return Keep();

    case State::kBang:
      if (byte == '-') {
        state_ = State::kBangDash;
        return Keep();
      }
      if (byte == '[' && !inSubset_) {
        state_ = State::kCdata;
        return true;
      }
      state_ = State::kDeclaration;
      return TakeInDeclaration(byte);

    case State::kBangDash:
      if (byte == '-') {
        state_ = State::kComment;
        return Keep();
      }
      state_ = State::kDeclaration;
      return TakeInDeclaration(byte);

    case State::kComment:
      // run_ counts the "-" that have just arrived, up to two. XML allows
      // only ">" after two.
      if (run_ == 2) {
        if (byte == '>') {
          End();
        } else if (byte != '-') {
          run_ = 0;
        }
        return Keep();
      }
      if (byte == '-') {
        ++run_;
        return Keep();
      }
      if (AtLimit() && !ContinuesCharacter(byte)) {
        // Cut the comment here. A "-" that the limiter has just kept becomes
        // the first of the two that end the comment.
        Cut();
        owed_ = static_cast<std::uint8_t>(1 - run_);
        run_ = 0;
        state_ = State::kCommentDropped;
        byte = '-';
        return true;
      }
      run_ = 0;
      return Keep();

    case State::kCommentDropped:
      if (byte == '>' && run_ == 2) {
        End();
        return true;
      }
      if (byte == '-') {
        run_ = static_cast<std::uint8_t>(std::min(run_ + 1, 2));
      } else {
        run_ = 0;
      }
      // A comment ends with three bytes, so the second "-" is in place
      // before the comment's own ">" arrives.
      if (owed_ > 0) {
        --owed_;
        byte = '-';
        return true;
      }
      return false;

    case State::kInstruction:
      // run_ is 1 after a "?".
      if (byte == '>' && run_ == 1) {
        End();
        return Keep();
      }
      if (AtLimit() && !whole_ && !ContinuesCharacter(byte)) {
        // Cut the instruction here. A "?" that the limiter has just kept
        // becomes the one that ends the instruction.
        Cut();
        const bool owed = run_ == 0;
        run_ = byte == '?' ? kOne : kNone;
        state_ = State::kInstructionDropped;
        byte = '?';
        return owed;
      }
      run_ = byte == '?' ? kOne : kNone;
      return Keep();

    case State::kInstructionDropped:
      if (byte == '>' && run_ == 1) {
        End();
        return true;
      }
      run_ = byte == '?' ? kOne : kNone;
      return false;

    case State::kCdata:
      // run_ counts the "]" that have just arrived, up to two.
      if (byte == '>' && run_ == 2) {
        End();
      } else if (byte == ']') {
        run_ = static_cast<std::uint8_t>(std::min(run_ + 1, 2));
      } else {
        run_ = 0;
      }
      return true;

    case State::kDeclaration:
      return TakeInDeclaration(byte);

    case State::kDeclarationValue:
      if (byte == quote_) {
        state_ = State::kDeclaration;
      }
      return true;

    case State::kTagSpace:
      return TakeBetweenAttributes(byte);

    case State::kTagAttribute:
      // The attribute's name, the "=", and any white space around it. The
      // limiter keeps these whatever their length.
      if (IsQuote(byte)) {
        BeginValue(byte);
      } else if (byte == '>') {
        End();
      }
      return Keep();

    case State::kValue:
      return TakeInValue(byte);

    case State::kValueDropped:
      if (byte != quote_) {
        return false;
      }
      state_ = State::kTagSpace;
      return Keep();

    case State::kTagDropped:
      if (byte == '>') {
        End();
        return true;
      }
      if (IsQuote(byte)) {
        quote_ = byte;
        state_ = State::kTagDroppedValue;
        return false;
      }
      // Outside a value, XML allows "/" only before the tag's ">". The
      // limiter keeps the first one, so that an empty-element tag stays one.
      if (byte == '/' && !slashKept_) {
        slashKept_ = true;
        return true;
      }
      return false;

    case State::kTagDroppedValue:
      if (byte == quote_) {
        state_ = State::kTagDropped;
      }
      return false;
  }
  return true;
}

bool XmlTokenLimiter::TakeInDeclaration(std::uint8_t byte) noexcept {
  if (IsQuote(byte)) {
    quote_ = byte;
    state_ = State::kDeclarationValue;
  } else if (byte == '[' && !inSubset_) {
    inSubset_ = true;
    state_ = State::kSubset;
  } else if (byte == '>') {
    End();
  }
  return true;
}

bool XmlTokenLimiter::TakeBetweenAttributes(std::uint8_t byte) noexcept {
  if (byte == '>') {
    End();
    return Keep();
  }
  if (byte == '/') {
    return Keep();
  }
  if (core::IsXmlSpace(static_cast<char>(byte))) {
    if (!AtLimit()) {
      return Keep();
    }
    // Past the limit, the tag needs no more white space, and a tag that
    // loses only white space is shortened too.
    Cut();
    return false;
  }
  if (AtLimit()) {
    // An attribute begins that the tag has no room for: drop it, and every
    // attribute after it.
    Cut();
    slashKept_ = false;
    if (IsQuote(byte)) {
      quote_ = byte;
      state_ = State::kTagDroppedValue;
    } else {
      state_ = State::kTagDropped;
    }
    return false;
  }
  if (IsQuote(byte)) {
    BeginValue(byte);
  } else {
    state_ = State::kTagAttribute;
  }
  return Keep();
}

void XmlTokenLimiter::BeginValue(std::uint8_t quote) noexcept {
  quote_ = quote;
  valueBytes_ = 0;
  inReference_ = false;
  tail_ = 0;
  state_ = State::kValue;
}

bool XmlTokenLimiter::TakeInValue(std::uint8_t byte) noexcept {
  if (byte == quote_) {
    state_ = State::kTagSpace;
    return Keep();
  }
  // Past either limit, the value ends at the next character that is not
  // inside a reference.
  if ((AtLimit() || valueBytes_ >= mostValueBytes_) && !inReference_ && !ContinuesCharacter(byte)) {
    Cut();
    state_ = State::kValueDropped;
    return false;
  }
  if (byte == '&') {
    inReference_ = true;
    reference_ = 0;
  } else if (byte == ';') {
    inReference_ = false;
  } else if (inReference_) {
    // Nothing this long is a reference: the parser rejects it.
    ++reference_;
    inReference_ = reference_ < kMostReferenceBytes;
  }
  ++valueBytes_;
  return Keep();
}

bool XmlTokenLimiter::Keep() noexcept {
  if (tokenBytes_ < mostTokenBytes_) {
    ++tokenBytes_;
  }
  return true;
}

bool XmlTokenLimiter::ContinuesCharacter(std::uint8_t byte) noexcept {
  // In UTF-8, a character's bytes after the first are 10xxxxxx, and a
  // character has at most three of them. In ISO-8859-1 such a byte is a
  // character by itself, and keeping three more of them does no harm.
  if (!core::ContinuesCharacter(byte) || tail_ >= 3) {
    return false;
  }
  ++tail_;
  return true;
}

void XmlTokenLimiter::End() noexcept { state_ = inSubset_ ? State::kSubset : State::kText; }

void XmlTokenLimiter::Cut() noexcept {
  if (!cut_) {
    cut_ = true;
    ++shortened_;
  }
}

}  // namespace bn::epub
