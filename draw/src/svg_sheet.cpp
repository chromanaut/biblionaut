#include "draw/svg_sheet.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <utility>

#include "core/text.h"

namespace bn::draw {

namespace {

// Returns the text without the `<!--` and `-->` that a sheet may be written
// inside, however many of them stand at its front.
std::string_view WithoutMarks(std::string_view text) noexcept {
  constexpr std::string_view kOpen = "<!--";
  constexpr std::string_view kClose = "-->";
  text = core::TrimAsciiSpace(text);
  for (;;) {
    if (text.starts_with(kOpen)) {
      text = core::TrimAsciiSpace({text.data() + kOpen.size(), text.size() - kOpen.size()});
    } else if (text.starts_with(kClose)) {
      text = core::TrimAsciiSpace({text.data() + kClose.size(), text.size() - kClose.size()});
    } else {
      return text;
    }
  }
}

bool BeginsName(char c) noexcept {
  const auto byte = static_cast<unsigned char>(c);
  return core::IsAsciiLetter(c) || c == '_' || c == '-' || byte >= 0x80U;
}

bool InName(char c) noexcept { return BeginsName(c) || core::IsAsciiDigit(c); }

// Parses one selector, if it is a kind this reader supports: a class or an
// element's name.
bool ReadSelector(std::string_view text, SvgSelector& selector) noexcept {
  text = core::TrimAsciiSpace(text);
  SvgSelector read;
  if (!text.empty() && text.front() == '.') {
    read.kind = SvgSelector::Kind::kClass;
    text = {text.data() + 1, text.size() - 1};
  } else {
    read.kind = SvgSelector::Kind::kElement;
  }
  if (text.empty() || !BeginsName(text.front()) || !std::all_of(text.begin(), text.end(), InName)) {
    return false;
  }
  read.name = text;
  selector = read;
  return true;
}

}  // namespace

std::size_t SvgSheetReader::Next(std::string_view text, SvgSheetToken& token) noexcept {
  token = SvgSheetToken();
  if (ruleEnded_) {
    ruleEnded_ = false;
    token.kind = SvgSheetToken::Kind::kRuleEnd;
    return 0;
  }
  if (state_ == State::kTelling && NextSelector(token)) {
    return 0;
  }
  std::size_t at = 0;
  while (at < text.size()) {
    const char c = text[at];
    ++at;
    if (Take(c, token)) {
      return at;
    }
  }
  return at;
}

bool SvgSheetReader::Take(char c, SvgSheetToken& token) noexcept {
  // The sheet reader ignores a comment anywhere except inside a string.
  if (inComment_) {
    if (afterStar_ && c == '/') {
      inComment_ = false;
      afterStar_ = false;
      afterComment_ = true;
    } else {
      afterStar_ = c == '*';
    }
    return false;
  }
  // A comment between two words ends the first token. Leave a separator
  // there without charging leading or trailing comments against the limit.
  if (afterComment_) {
    afterComment_ = false;
    if (state_ == State::kSelectors) {
      // A comment may separate the dot from a class name, as in `./**/a`.
      // Keep it from joining parts of a name, `<!--` or `-->`. The two
      // hyphens count as name characters unless they end a complete mark.
      if (selectorsSize_ > 0) {
        const char last = selectors_[selectorsSize_ - 1];
        const bool joinsMark = (last == '<' && c == '!') || (last == '!' && c == '-') || (last == '-' && c == '>');
        if (joinsMark || (InName(last) && InName(c) && !WithoutMarks({selectors_.data(), selectorsSize_}).empty())) {
          static_cast<void>(Byte(' ', token));
        }
      }
    } else if (!core::IsAsciiSpace(c) && c != ';' && c != '}' && c != '{' && c != ':') {
      if ((state_ == State::kValue && valueSize_ > 0 && !core::IsAsciiSpace(value_[valueSize_ - 1])) ||
          state_ == State::kProperty) {
        static_cast<void>(Byte(' ', token));
      }
    }
  }
  if (!string_.Open()) {
    if (afterSlash_) {
      afterSlash_ = false;
      if (c == '*') {
        inComment_ = true;
        return false;
      }
      // The `/` held back did not begin a comment. On its own it ends
      // nothing, so it produces no item to report.
      static_cast<void>(Byte('/', token));
    }
    if (c == '/') {
      afterSlash_ = true;
      return false;
    }
  }
  return Byte(c, token);
}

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

bool SvgSheetReader::Byte(char c, SvgSheetToken& token) noexcept {
  switch (state_) {
    case State::kSelectors:
      if (string_.Take(c)) {
        // Part of selectors that this reader does not support; kept, so that
        // the sheet reader reports them as dropped.
      } else if (c == '{') {
        const std::string_view written = WithoutMarks({selectors_.data(), selectorsSize_});
        if (!written.empty() && written.front() == '@') {
          dropped_ |= std::to_underlying(SvgSheetDropped::kAtRule);
          Skip(1);
        } else if (ReadSelectors()) {
          state_ = State::kTelling;
          return NextSelector(token);
        } else {
          Skip(1);
        }
        return false;
      } else if (c == ';') {
        // An `@` rule with no block, such as `@import`, ends here. After any
        // other text, a semicolon is part of selectors that this reader does
        // not support.
        const std::string_view written = WithoutMarks({selectors_.data(), selectorsSize_});
        if (!written.empty() && written.front() == '@') {
          dropped_ |= std::to_underlying(SvgSheetDropped::kAtRule);
          selectorsSize_ = 0;
          selectorsTooLong_ = false;
          return false;
        }
      } else if (c == '}') {
        // A `}` with no rule open: the text before it is not a rule.
        selectorsSize_ = 0;
        selectorsTooLong_ = false;
        return false;
      }
      if (selectorsSize_ < selectors_.size()) {
        selectors_[selectorsSize_] = c;
        ++selectorsSize_;
      } else {
        selectorsTooLong_ = true;
      }
      return false;

    case State::kTelling:
      // The sheet reader consumes nothing until it has reported every selector.
      return false;

    case State::kProperty:
      if (propertySize_ == 0) {
        propertyEnded_ = false;
        splitProperty_ = false;
      }
      if (c == ':') {
        if (splitProperty_) {
          propertySize_ = 0;
        }
        state_ = State::kValue;
        valueSize_ = 0;
        brackets_ = 0;
      } else if (c == ';') {
        // A name with no value: no declaration.
        propertySize_ = 0;
        declarationTooLong_ = false;
      } else if (c == '}') {
        state_ = State::kSelectors;
        selectorsSize_ = 0;
        selectorsTooLong_ = false;
        token.kind = SvgSheetToken::Kind::kRuleEnd;
        return true;
      } else if (c == '{') {
        // A block where a declaration should be: the sheet reader skips it,
        // and the rule continues after it.
        Skip(1);
        resume_ = State::kProperty;
      } else if (core::IsAsciiSpace(c)) {
        propertyEnded_ = propertySize_ != 0;
      } else {
        splitProperty_ = splitProperty_ || propertyEnded_;
        if (propertySize_ < property_.size()) {
          property_[propertySize_] = core::AsciiLower(c);
          ++propertySize_;
        } else {
          declarationTooLong_ = true;
        }
      }
      return false;

    case State::kValue:
      if (string_.Take(c)) {
        // Kept as written.
      } else if (c == '(') {
        brackets_ = static_cast<std::uint8_t>(std::min(brackets_ + 1, 255));
      } else if (c == ')') {
        brackets_ = static_cast<std::uint8_t>(brackets_ > 0 ? brackets_ - 1 : 0);
      } else if (c == ';' && brackets_ == 0) {
        state_ = State::kProperty;
        return EndDeclaration(token);
      } else if (c == '}') {
        // The rule ends, and its last declaration with it.
        state_ = State::kSelectors;
        selectorsSize_ = 0;
        selectorsTooLong_ = false;
        if (EndDeclaration(token)) {
          ruleEnded_ = true;
        } else {
          token.kind = SvgSheetToken::Kind::kRuleEnd;
        }
        return true;
      } else if (c == '{') {
        // A block inside a value makes the declaration one that this reader
        // does not support.
        propertySize_ = 0;
        declarationTooLong_ = false;
        Skip(1);
        resume_ = State::kProperty;
        return false;
      }
      if (valueSize_ < value_.size()) {
        value_[valueSize_] = c;
        ++valueSize_;
      } else {
        declarationTooLong_ = true;
      }
      return false;

    case State::kSkipping:
      if (string_.Take(c)) {
        // A brace in a string does not open or close a block.
      } else if (c == '{') {
        depth_ = std::min<std::uint32_t>(depth_ + 1, UINT32_MAX - 1);
      } else if (c == '}') {
        --depth_;
        if (depth_ == 0) {
          state_ = resume_;
          selectorsSize_ = 0;
          selectorsTooLong_ = false;
          propertySize_ = 0;
          declarationTooLong_ = false;
        }
      }
      return false;
  }
  return false;
}

bool SvgSheetReader::ReadSelectors() noexcept {
  const bool tooLong = selectorsTooLong_;
  const std::string_view written = WithoutMarks({selectors_.data(), selectorsSize_});
  selectorsTooLong_ = false;
  if (tooLong) {
    dropped_ |= std::to_underlying(SvgSheetDropped::kTooLong);
    return false;
  }
  if (written.empty()) {
    dropped_ |= std::to_underlying(SvgSheetDropped::kSelector);
    return false;
  }
  for (std::string_view rest = written;;) {
    const std::size_t comma = rest.find(',');
    SvgSelector selector;
    const auto upTo = static_cast<std::ptrdiff_t>(std::min(comma, rest.size()));
    if (!ReadSelector(std::string_view(rest.begin(), rest.begin() + upTo), selector)) {
      dropped_ |= std::to_underlying(SvgSheetDropped::kSelector);
      return false;
    }
    if (comma == std::string_view::npos) {
      break;
    }
    rest.remove_prefix(comma + 1);
  }
  // The sheet reader reports them from where the marks before them end.
  telling_ = static_cast<std::size_t>(written.data() - selectors_.data());
  tellingEnd_ = telling_ + written.size();
  return true;
}

bool SvgSheetReader::NextSelector(SvgSheetToken& token) noexcept {
  if (telling_ >= tellingEnd_) {
    state_ = State::kProperty;
    propertySize_ = 0;
    declarationTooLong_ = false;
    return false;
  }
  const std::string_view rest(selectors_.data() + telling_, tellingEnd_ - telling_);
  const std::size_t comma = rest.find(',');
  const std::size_t length = comma == std::string_view::npos ? rest.size() : comma;
  telling_ += comma == std::string_view::npos ? rest.size() : comma + 1;
  // ReadSelectors() already parsed each one when the `{` arrived.
  static_cast<void>(
      ReadSelector(std::string_view(rest.begin(), rest.begin() + static_cast<std::ptrdiff_t>(length)), token.selector));
  token.kind = SvgSheetToken::Kind::kSelector;
  return true;
}

bool SvgSheetReader::EndDeclaration(SvgSheetToken& token) noexcept {
  const bool tooLong = declarationTooLong_;
  const std::string_view property(property_.data(), propertySize_);
  const std::string_view value = core::TrimAsciiSpace({value_.data(), valueSize_});
  propertySize_ = 0;
  declarationTooLong_ = false;
  string_ = SvgCssString();
  brackets_ = 0;
  if (tooLong) {
    dropped_ |= std::to_underlying(SvgSheetDropped::kTooLong);
    return false;
  }
  if (property.empty()) {
    return false;
  }
  token.kind = SvgSheetToken::Kind::kDeclaration;
  token.property = property;
  token.value = value;
  return true;
}

void SvgSheetReader::Skip(std::uint32_t depth) noexcept {
  state_ = State::kSkipping;
  resume_ = State::kSelectors;
  depth_ = depth;
  string_ = SvgCssString();
}

void SvgSheetReader::Finish() noexcept {
  const bool inRule = state_ != State::kSelectors || ruleEnded_;
  const bool leftOver = !WithoutMarks({selectors_.data(), selectorsSize_}).empty() || selectorsTooLong_;
  if (inRule || inComment_ || string_.Open() || leftOver) {
    dropped_ |= std::to_underlying(SvgSheetDropped::kUnended);
  }
  const std::uint8_t dropped = dropped_;
  *this = SvgSheetReader();
  dropped_ = dropped;
}

}  // namespace bn::draw
