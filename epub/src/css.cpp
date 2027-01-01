#include "epub/css.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <utility>

#include "core/byte_source.h"
#include "core/metrics.h"
#include "core/text.h"
#include "css_declarations.h"
#include "css_selectors.h"
#include "css_sink.h"
#include "css_text.h"

// Splits a sheet into rules and at-rules, and evaluates media queries.
// css_selectors.cpp parses the selectors of a rule, and css_declarations.cpp
// parses its declarations.

namespace bn::epub {

namespace {

using core::After;
using core::First;
using core::SameButForCase;
using css::Declare;
using css::LowerInPlace;
using css::NextPiece;
using css::ReadSelector;
using css::SelectorEnd;
using css::Sink;
using css::TakeName;
using css::Trimmed;
using css::ViewOf;

// The sheets that CssReader began, and the rules that it reported.
core::Counter cssSheets{"css_sheets"};
core::Counter cssRules{"css_rules"};

// Returns the URL in `url(x)`, `url("x")`, or `"x"`, and sets `after` to the
// text after it. Returns an empty view if `text` begins with none of those.
std::string_view TakeUrl(std::string_view text, std::string_view& after) noexcept {
  text = Trimmed(text);
  if (text.size() >= 4 && SameButForCase(First(text, 4), "url(")) {
    const std::size_t close = text.find(')');
    if (close == std::string_view::npos) {
      return {};
    }
    after = After(text, close + 1);
    text = Trimmed(First(After(text, 4), close - 4));
    if (text.size() >= 2 && (text.front() == '"' || text.front() == '\'') && text.back() == text.front()) {
      text = First(After(text, 1), text.size() - 2);
    }
    return text;
  }
  if (!text.empty() && (text.front() == '"' || text.front() == '\'')) {
    const std::size_t close = text.find(text.front(), 1);
    if (close == std::string_view::npos) {
      return {};
    }
    after = After(text, close + 1);
    return First(After(text, 1), close - 1);
  }
  return {};
}

// Returns a prelude without the byte order mark that some files begin with, and
// without the `<!--` and `-->` that can surround a sheet in an HTML page.
std::span<char> Unwrapped(std::span<char> text) noexcept {
  text = Trimmed(text);
  for (const std::string_view wrapper :
       {std::string_view("\xEF\xBB\xBF"), std::string_view("<!--"), std::string_view("-->")}) {
    if (ViewOf(text).starts_with(wrapper)) {
      text = Trimmed(text.subspan(wrapper.size()));
    }
  }
  return text;
}

}  // namespace

// css.h states this size.
static_assert(sizeof(CssReader) < 2048);

bool CssMediaApplies(std::string_view query) noexcept {
  query = Trimmed(query);
  if (query.empty()) {
    return true;
  }
  // A list applies if any query in it applies.
  while (!query.empty()) {
    const std::size_t comma = query.find(',');
    std::string_view one = Trimmed(First(query, comma));
    query = comma == std::string_view::npos ? std::string_view() : After(query, comma + 1);
    // A condition in parentheses would depend on the device (docs/css.md).
    if (one.empty() || one.contains('(')) {
      continue;
    }
    bool turned = false;
    std::string_view word = NextPiece(one);
    if (SameButForCase(word, "not")) {
      turned = true;
      word = NextPiece(one);
    } else if (SameButForCase(word, "only")) {
      word = NextPiece(one);
    }
    if (word.empty() || !Trimmed(one).empty()) {
      continue;  // An unsupported or invalid query.
    }
    const bool screen = SameButForCase(word, "all") || SameButForCase(word, "screen");
    if (screen != turned) {
      return true;
    }
  }
  return false;
}

void CssReader::Begin(core::ByteSource& source, CssHandler& handler) noexcept {
  source_ = &source;
  handler_ = &handler;
  status_ = CssStatus::kOk;
  finished_ = false;
  place_ = Place::kPrelude;
  inComment_ = false;
  slash_ = false;
  star_ = false;
  quote_ = 0;
  escaped_ = false;
  ruleTold_ = false;
  skipDepth_ = 0;
  mediaDepth_ = 0;
  rules_ = 0;
  declarations_ = 0;
  dropped_ = {};
  ClearText();
  cssSheets.Add();
}

bool CssReader::Step() noexcept {
  if (source_ == nullptr || finished_ || status_ != CssStatus::kOk) {
    return false;
  }
  std::array<std::uint8_t, kChunkBytes> chunk;  // NOLINT(cppcoreguidelines-pro-type-member-init): filled by the read.
  const std::ptrdiff_t read = source_->Read(chunk);
  if (read < 0 || static_cast<std::size_t>(read) > chunk.size()) {
    status_ = CssStatus::kSourceFailed;
    return false;
  }
  if (read == 0) {
    End();
    finished_ = true;
    return false;
  }
  for (std::size_t i = 0; i < static_cast<std::size_t>(read); ++i) {
    Take(static_cast<char>(chunk[i]));
  }
  return true;
}

CssStatus CssReader::Read(core::ByteSource& source, CssHandler& handler) noexcept {
  Begin(source, handler);
  while (Step()) {
  }
  return status_;
}

void CssReader::Drop(CssDropped dropped, std::string_view text) noexcept {
  ++dropped_[std::to_underlying(dropped)];
  handler_->OnDropped(dropped, text);
}

void CssReader::ClearText() noexcept {
  length_ = 0;
  tooLong_ = false;
  parens_ = 0;
  braces_ = 0;
}

void CssReader::Keep(char ch) noexcept {
  const std::size_t room = place_ == Place::kPrelude ? kMaxPrelude : kMaxDeclaration;
  if (length_ < room) {
    text_[length_++] = ch;
  } else {
    tooLong_ = true;
  }
}

// Removes comments, except inside quotes and after a backslash, so that the
// functions below never see one.
void CssReader::Take(char ch) noexcept {
  if (inComment_) {
    if (star_ && ch == '/') {
      inComment_ = false;
    }
    star_ = ch == '*';
    return;
  }
  if (quote_ == 0 && !escaped_) {
    if (slash_) {
      slash_ = false;
      if (ch == '*') {
        inComment_ = true;
        star_ = false;
        return;
      }
      TakeText('/');
    }
    if (ch == '/') {
      slash_ = true;  // The next byte shows whether this opens a comment.
      return;
    }
  }
  TakeText(ch);
}

void CssReader::TakeText(char ch) noexcept {
  // A byte inside quotes or after a backslash has no special meaning.
  if (quote_ != 0 || escaped_) {
    if (place_ != Place::kSkippedBlock) {
      Keep(ch);
    }
    if (escaped_) {
      escaped_ = false;
    } else if (ch == '\\') {
      escaped_ = true;
    } else if (ch == quote_ || ch == '\n') {
      quote_ = 0;  // A string ends at its closing quote, or at the end of the line.
    }
    return;
  }
  if (ch == '"' || ch == '\'') {
    quote_ = ch;
  } else if (ch == '\\') {
    escaped_ = true;
  }
  switch (place_) {
    case Place::kPrelude:
      TakePrelude(ch);
      break;
    case Place::kFontFace:
    case Place::kDeclarations:
      TakeDeclarations(ch);
      break;
    case Place::kSkippedBlock:
      TakeSkipped(ch);
      break;
  }
}

void CssReader::TakePrelude(char ch) noexcept {
  if (length_ == 0 && core::IsAsciiSpace(ch)) {
    return;
  }
  if (ch == '{') {
    // A `{` begins a block even inside brackets, so that an unclosed bracket
    // does not consume the rest of the sheet.
    EndPrelude(true);
    return;
  }
  if (ch == '(' || ch == '[') {
    ++parens_;
  } else if ((ch == ')' || ch == ']') && parens_ > 0) {
    --parens_;
  } else if (parens_ == 0) {
    if (ch == ';' && IsAtRule()) {
      EndPrelude(false);
      return;
    }
    if (ch == '}') {
      // The end of an `@media` block, or a stray `}`. CssReader discards the
      // text before it.
      mediaDepth_ -= mediaDepth_ > 0 ? 1 : 0;
      ClearText();
      return;
    }
  }
  Keep(ch);
}

void CssReader::TakeDeclarations(char ch) noexcept {
  if (ch == '{') {
    ++braces_;
  } else if (ch == '}') {
    if (braces_ == 0) {
      EndDeclaration();
      EndRule();
      return;
    }
    --braces_;
  } else if (ch == '(' || ch == '[') {
    ++parens_;
  } else if ((ch == ')' || ch == ']') && parens_ > 0) {
    --parens_;
  } else if (ch == ';' && parens_ == 0 && braces_ == 0) {
    EndDeclaration();
    return;
  }
  Keep(ch);
}

void CssReader::TakeSkipped(char ch) noexcept {
  if (ch == '{') {
    ++skipDepth_;
  } else if (ch == '}' && --skipDepth_ == 0) {
    place_ = Place::kPrelude;
    ClearText();
  }
}

void CssReader::SkipBlock() noexcept {
  place_ = Place::kSkippedBlock;
  skipDepth_ = 1;
}

bool CssReader::IsAtRule() noexcept {
  const std::span<char> text = Unwrapped(std::span<char>(text_).first(length_));
  return !text.empty() && text.front() == '@';
}

void CssReader::EndPrelude(bool block) noexcept {
  const std::span<char> text = Unwrapped(std::span<char>(text_).first(length_));
  const bool tooLong = tooLong_;
  ClearText();
  if (tooLong) {
    Drop(CssDropped::kTooLong, ViewOf(text));
    if (block) {
      SkipBlock();
    }
    return;
  }
  if (!text.empty() && text.front() == '@') {
    EndAtRule(text, block);
    return;
  }
  if (!block) {
    return;
  }
  BeginRule(text);
}

void CssReader::EndAtRule(std::span<char> text, bool block) noexcept {
  std::size_t at = 1;
  const std::string_view name = TakeName(text, at);
  LowerInPlace(text.subspan(1, name.size()));
  const std::string_view rest = Trimmed(ViewOf(text.subspan(std::min(at, text.size()))));
  if (name == "font-face" && block && rest.empty() && handler_->OnFontFaceBegin()) {
    place_ = Place::kFontFace;
    return;
  }
  if (name == "media" && block) {
    if (CssMediaApplies(rest)) {
      ++mediaDepth_;  // CssReader reads the rules in the block as it reads any others.
    } else {
      Drop(CssDropped::kMedia, rest);
      SkipBlock();
    }
    return;
  }
  if (name == "import" && !block) {
    std::string_view media;
    const std::string_view url = TakeUrl(rest, media);
    if (!url.empty() && CssMediaApplies(media)) {
      handler_->OnImport(url);
      return;
    }
  }
  Drop(CssDropped::kAtRule, name);
  if (block) {
    SkipBlock();
  }
}

void CssReader::BeginRule(std::span<char> selectors) noexcept {
  // Calls OnRuleBegin() only before the rule's first valid selector, because
  // CssReader does not report a rule without one.
  class Announcing final : public CssHandler {
   public:
    explicit Announcing(CssHandler& handler) noexcept : handler_(handler) {}
    void OnRuleBegin() noexcept override {}
    void OnSelector(const CssSelector& selector) noexcept override {
      if (!told) {
        handler_.OnRuleBegin();
        told = true;
      }
      handler_.OnSelector(selector);
    }
    void OnDeclaration(const CssDeclaration& /*declaration*/) noexcept override {}
    void OnRuleEnd() noexcept override {}
    void OnImport(std::string_view /*url*/) noexcept override {}
    void OnDropped(CssDropped dropped, std::string_view text) noexcept override { handler_.OnDropped(dropped, text); }
    bool told = false;

   private:
    CssHandler& handler_;
  };
  Announcing announcing(*handler_);
  const Sink announcingSink = {.handler = announcing, .declarations = nullptr, .dropped = &dropped_};
  while (!selectors.empty()) {
    const std::size_t end = SelectorEnd(selectors);
    (void)ReadSelector(announcingSink, selectors.first(end));
    selectors = selectors.subspan(std::min(end + 1, selectors.size()));
  }
  ruleTold_ = announcing.told;
  if (!ruleTold_) {
    Drop(CssDropped::kRule, {});
    SkipBlock();
    return;
  }
  place_ = Place::kDeclarations;
}

void CssReader::EndDeclaration() noexcept {
  const std::string_view text = Trimmed(std::string_view(text_.data(), length_));
  const bool tooLong = tooLong_;
  ClearText();
  if (tooLong) {
    if (place_ == Place::kFontFace) {
      handler_->OnFontDescriptor({}, {});
    }
    Drop(CssDropped::kTooLong, text);
    return;
  }
  if (place_ == Place::kFontFace) {
    if (!text.empty()) {
      const auto colon = text.find(':');
      if (colon == std::string_view::npos) {
        handler_->OnFontDescriptor({}, {});
      } else {
        handler_->OnFontDescriptor(Trimmed(First(text, colon)), Trimmed(After(text, colon + 1)));
      }
    }
    return;
  }
  Declare(Sink{.handler = *handler_, .declarations = &declarations_, .dropped = &dropped_}, text);
}

void CssReader::EndRule() noexcept {
  if (place_ == Place::kFontFace) {
    handler_->OnFontFaceEnd();
  }
  if (ruleTold_) {
    handler_->OnRuleEnd();
    ++rules_;
    cssRules.Add();
  }
  ruleTold_ = false;
  place_ = Place::kPrelude;
  ClearText();
}

void CssReader::End() noexcept {
  if (slash_) {
    slash_ = false;
    TakeText('/');
  }
  quote_ = 0;
  escaped_ = false;
  switch (place_) {
    case Place::kFontFace:
    case Place::kDeclarations:
      // The end of the sheet ends the rule.
      EndDeclaration();
      EndRule();
      break;
    case Place::kPrelude:
      // The end of the sheet also ends an at-rule without a `;`.
      if (IsAtRule()) {
        EndPrelude(false);
      }
      break;
    case Place::kSkippedBlock:
      break;
  }
  place_ = Place::kPrelude;
  ClearText();
}

}  // namespace bn::epub
