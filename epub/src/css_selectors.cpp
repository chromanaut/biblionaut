#include "css_selectors.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "core/text.h"
#include "core/utf8.h"
#include "css_sink.h"
#include "css_text.h"
#include "epub/css.h"

namespace bn::epub {

namespace {

using core::AsciiLower;
using css::LowerInPlace;
using css::TakeName;
using css::ViewOf;

// Decodes an escape. `at` is the position after its backslash. Writes the
// character at `out`, and moves `at` past the escape and `out` past the
// character.
void TakeEscape(std::span<char> text, std::size_t& at, std::size_t& out) noexcept {
  if (!core::IsAsciiHexDigit(text[at])) {
    text[out++] = text[at++];
    return;
  }
  // Up to six hex digits of a code point, and one optional space.
  std::uint32_t code = 0;
  for (int digits = 0; digits < 6 && at < text.size() && core::IsAsciiHexDigit(text[at]); ++digits, ++at) {
    code = (code * 16) + static_cast<std::uint32_t>(core::AsciiHexValue(text[at]));
  }
  if (at < text.size() && core::IsAsciiSpace(text[at])) {
    ++at;
  }
  if (code == 0 || !core::IsScalarValue(code)) {
    // An invalid code point becomes U+FFFD, as CSS specifies. U+FFFD needs
    // three bytes, and the function decodes the text in place, so it must not
    // write past the byte that it reads next. If three bytes do not fit, as
    // after "\0", it writes `?`.
    code = at - out >= 3 ? core::kReplacementCharacter : '?';
  }
  // The UTF-8 of a valid code point is never longer than its escape.
  std::array<char, core::kMostCharacterBytes> bytes{};
  const std::size_t count = core::EncodeCharacter(code, bytes);
  for (std::size_t i = 0; i < count; ++i) {
    text[out++] = bytes[i];
  }
}

// Reads the string whose opening quote is at `at`, decodes its escapes in place,
// and moves `at` past the closing quote. Returns false if the line or the text
// ends first.
bool TakeString(std::span<char> text, std::size_t& at, std::string_view& string) noexcept {
  const char quote = text[at++];
  const std::size_t start = at;
  std::size_t out = at;
  while (at < text.size()) {
    const char ch = text[at];
    if (ch == quote) {
      ++at;
      string = {text.data() + start, out - start};
      return true;
    }
    if (ch == '\n') {
      return false;
    }
    if (ch != '\\') {
      text[out++] = ch;
      ++at;
    } else if (at + 1 >= text.size()) {
      return false;
    } else if (text[at + 1] == '\n') {
      at += 2;  // CSS removes an escaped line end from a string.
    } else {
      ++at;
      TakeEscape(text, at, out);
    }
  }
  return false;
}

void SkipSpaces(std::span<const char> text, std::size_t& at) noexcept {
  while (at < text.size() && core::IsAsciiSpace(text[at])) {
    ++at;
  }
}

// Reads the rest of an attribute test after the attribute's name, and moves `at`
// past the `]`. Returns false if the test is invalid.
bool TakeAttributeValue(std::span<char> text, std::size_t& at, CssAttribute& attribute) noexcept {
  SkipSpaces(text, at);
  if (at < text.size() && text[at] == ']') {
    ++at;
    return true;
  }

  struct Asking {
    char mark;
    CssAttributeTest test;
  };
  constexpr std::array<Asking, 5> kAskings = {{{'~', CssAttributeTest::kWord},
                                               {'|', CssAttributeTest::kDash},
                                               {'^', CssAttributeTest::kBegins},
                                               {'$', CssAttributeTest::kEnds},
                                               {'*', CssAttributeTest::kContains}}};
  if (at < text.size() && text[at] == '=') {
    attribute.test = CssAttributeTest::kEquals;
    ++at;
  } else {
    const auto asking = std::ranges::find_if(kAskings, [&text, at](const Asking& one) {
      return at + 1 < text.size() && text[at] == one.mark && text[at + 1] == '=';
    });
    if (asking == kAskings.end()) {
      return false;
    }
    attribute.test = asking->test;
    at += 2;
  }
  SkipSpaces(text, at);
  if (at < text.size() && (text[at] == '"' || text[at] == '\'')) {
    if (!TakeString(text, at, attribute.value)) {
      return false;
    }
  } else {
    attribute.value = TakeName(text, at);
    if (attribute.value.empty()) {
      return false;
    }
  }

  // An optional flag follows the value: `i` ignores case, and `s`, the default,
  // does not.
  SkipSpaces(text, at);
  if (at < text.size() && text[at] != ']') {
    const std::string_view flag = TakeName(text, at);
    if (flag.size() != 1 || (AsciiLower(flag.front()) != 'i' && AsciiLower(flag.front()) != 's')) {
      return false;
    }
    attribute.anyCase = AsciiLower(flag.front()) == 'i';
    SkipSpaces(text, at);
  }
  if (at >= text.size() || text[at] != ']') {
    return false;
  }
  ++at;
  return true;
}

// Reads the attribute test whose `[` is at `at`, and moves `at` past the `]`.
// Returns false if the test is invalid.
bool TakeAttribute(std::span<char> text, std::size_t& at, CssAttribute& attribute) noexcept {
  attribute = CssAttribute();
  ++at;
  SkipSpaces(text, at);

  // The name can have a namespace prefix and a `|` before it. `*|` means any
  // namespace. `|` alone means no namespace, as a name without a prefix does.
  bool mayHavePrefix = true;
  if (at + 1 < text.size() && text[at] == '*' && text[at + 1] == '|') {
    attribute.anyPrefix = true;
    mayHavePrefix = false;
    at += 2;
  } else if (at + 1 < text.size() && text[at] == '|' && text[at + 1] != '=') {
    mayHavePrefix = false;
    ++at;
  }
  const std::size_t nameStart = at;
  std::size_t nameLength = TakeName(text, at).size();
  if (nameLength == 0) {
    return false;
  }
  std::size_t localStart = 0;
  std::size_t localLength = 0;
  if (mayHavePrefix && at + 1 < text.size() && text[at] == '|' && text[at + 1] != '=') {
    // The first name was the prefix.
    localStart = ++at;
    localLength = TakeName(text, at).size();
    if (localLength == 0) {
      return false;
    }
  }
  if (!TakeAttributeValue(text, at, attribute)) {
    return false;
  }

  // Rewrites the name in place as a document writes it: in lowercase, and with a
  // `:` after the prefix. The function does this only after it has accepted the
  // whole test, because ReadSelector() reports an invalid test without these
  // changes.
  if (localLength != 0) {
    text[nameStart + nameLength] = ':';
    for (std::size_t i = 0; i < localLength; ++i) {
      text[nameStart + nameLength + 1 + i] = text[localStart + i];
    }
    nameLength += 1 + localLength;
  }
  LowerInPlace(text.subspan(nameStart, nameLength));
  attribute.name = ViewOf(text.subspan(nameStart, nameLength));
  return true;
}

// Moves `at` from an opening bracket to just after the bracket that closes it,
// or to the end of the text.
void SkipBrackets(std::span<const char> text, std::size_t& at) noexcept {
  std::uint32_t depth = 0;
  char quote = 0;
  for (; at < text.size(); ++at) {
    const char ch = text[at];
    if (quote != 0) {
      if (ch == '\\') {
        ++at;
      } else if (ch == quote) {
        quote = 0;
      }
    } else if (ch == '"' || ch == '\'') {
      quote = ch;
    } else if (ch == '(' || ch == '[') {
      ++depth;
    } else if (ch == ')' || ch == ']') {
      if (--depth == 0) {
        ++at;
        return;
      }
    }
  }
}

}  // namespace

std::string_view css::TakeName(std::span<char> text, std::size_t& at) noexcept {
  const std::size_t start = at;
  std::size_t out = at;
  // A name begins with a letter, `_`, a non-ASCII character, or an escape, with
  // an optional `-` before it. It can also begin with `--`.
  std::size_t first = at;
  if (first < text.size() && text[first] == '-') {
    ++first;
  }
  if (first >= text.size() || core::IsAsciiDigit(text[first]) || (!IsNameByte(text[first]) && text[first] != '\\') ||
      (text[first] == '-' && first == at)) {
    return {};
  }
  while (at < text.size()) {
    const char ch = text[at];
    if (IsNameByte(ch)) {
      text[out++] = ch;
      ++at;
    } else if (ch == '\\' && at + 1 < text.size() && text[at + 1] != '\n') {
      ++at;
      TakeEscape(text, at, out);
    } else {
      break;
    }
  }
  return {text.data() + start, out - start};
}

void css::LowerInPlace(std::span<char> text) noexcept {
  for (char& ch : text) {
    ch = AsciiLower(ch);
  }
}

bool css::ReadSelector(const Sink& sink, std::span<char> text) noexcept {
  text = Trimmed(text);
  const std::string_view whole = ViewOf(text);
  std::array<CssCompound, CssReader::kMaxCompounds> compounds;
  std::array<std::string_view, CssReader::kMaxClasses> classes;
  std::array<CssAttribute, CssReader::kMaxAttributes> attributes;
  // For each part, the index of its first class in `classes` and its number of
  // classes, and the same for its attribute tests.
  std::array<std::size_t, CssReader::kMaxCompounds> classStart{};
  std::array<std::size_t, CssReader::kMaxCompounds> classCount{};
  std::array<std::size_t, CssReader::kMaxCompounds> attributeStart{};
  std::array<std::size_t, CssReader::kMaxCompounds> attributeCount{};
  std::size_t compoundCount = 0;
  std::size_t classTotal = 0;
  std::size_t attributeTotal = 0;
  std::uint32_t ids = 0;
  std::uint32_t classLike = 0;
  std::uint32_t elementLike = 0;
  CssPseudoElement pseudoElement = CssPseudoElement::kNone;
  CssCombinator combinator = CssCombinator::kFirst;
  bool wantPart = true;  // A part must come next: at the start, and after a `>` or a `+`.

  std::size_t at = 0;
  while (at < text.size()) {
    bool space = false;
    while (at < text.size() && core::IsAsciiSpace(text[at])) {
      ++at;
      space = true;
    }
    if (at >= text.size()) {
      break;
    }
    const char ch = text[at];
    if (ch == '~') {
      sink.Drop(CssDropped::kSelectorCombinator, whole);
      return false;
    }
    if (ch == '>' || ch == '+') {
      if (wantPart) {
        sink.Drop(CssDropped::kSelectorOther, whole);
        return false;
      }
      combinator = ch == '>' ? CssCombinator::kChild : CssCombinator::kAdjacent;
      wantPart = true;
      ++at;
      continue;
    }
    if (!wantPart) {
      if (!space) {
        sink.Drop(CssDropped::kSelectorOther, whole);
        return false;
      }
      combinator = CssCombinator::kDescendant;
    }
    if (pseudoElement != CssPseudoElement::kNone || compoundCount == compounds.size()) {
      // Nothing may follow a pseudo-element, and a selector has at most
      // kMaxCompounds parts.
      sink.Drop(CssDropped::kSelectorOther, whole);
      return false;
    }

    // One part: an element's name or `*`, and then classes, an ID, attribute
    // tests, and pseudo-classes, in any order.
    CssCompound& compound = compounds[compoundCount];
    compound = CssCompound();
    compound.combinator = combinator;
    classStart[compoundCount] = classTotal;
    attributeStart[compoundCount] = attributeTotal;
    bool any = false;
    bool link = false;  // Whether the part has a test of `href` for `:link`.
    if (ch == '*') {
      any = true;
      ++at;
    } else if (ch != '.' && ch != '#' && ch != ':' && ch != '[') {
      const std::size_t start = at;
      const std::string_view element = TakeName(text, at);
      if (element.empty()) {
        sink.Drop(CssDropped::kSelectorOther, whole);
        return false;
      }
      LowerInPlace(text.subspan(start, element.size()));
      compound.element = element;
      ++elementLike;
      any = true;
    }
    if (at < text.size() && text[at] == '|') {
      sink.Drop(CssDropped::kSelectorOther, whole);  // The name has a namespace prefix.
      return false;
    }
    while (at < text.size() && !core::IsAsciiSpace(text[at]) && text[at] != '>' && text[at] != '+' && text[at] != '~') {
      const char mark = text[at];
      if (pseudoElement != CssPseudoElement::kNone) {
        sink.Drop(CssDropped::kSelectorOther, whole);  // Nothing may follow a pseudo-element.
        return false;
      }
      if (mark == '[') {
        if (attributeTotal == attributes.size()) {
          sink.Drop(CssDropped::kSelectorOther, whole);
          return false;
        }
        if (!TakeAttribute(text, at, attributes[attributeTotal])) {
          sink.Drop(CssDropped::kSelectorAttribute, whole);
          return false;
        }
        ++attributeTotal;
        ++classLike;
        any = true;
        continue;
      }
      if (mark == '.' || mark == '#') {
        ++at;
        const std::string_view name = TakeName(text, at);
        if (name.empty() || (mark == '#' && !compound.id.empty()) || (mark == '.' && classTotal == classes.size())) {
          sink.Drop(CssDropped::kSelectorOther, whole);
          return false;
        }
        if (mark == '#') {
          compound.id = name;
          ++ids;
        } else {
          classes[classTotal++] = name;
          ++classLike;
        }
        any = true;
        continue;
      }
      if (mark != ':') {
        sink.Drop(CssDropped::kSelectorOther, whole);
        return false;
      }
      // A pseudo-class has one colon, and a pseudo-element has two. The four
      // oldest pseudo-elements may also have one.
      const std::size_t colon = at;
      ++at;
      bool element = false;
      if (at < text.size() && text[at] == ':') {
        element = true;
        ++at;
      }
      const std::size_t nameStart = at;
      const std::string_view name = TakeName(text, at);
      if (name.empty()) {
        sink.Drop(CssDropped::kSelectorOther, whole);
        return false;
      }
      LowerInPlace(text.subspan(nameStart, name.size()));
      const bool brackets = at < text.size() && text[at] == '(';
      if (brackets) {
        SkipBrackets(text, at);
      }
      element = element || name == "first-letter" || name == "first-line" || name == "before" || name == "after";
      if (element && (name == "first-letter" || name == "before" || name == "after")) {
        pseudoElement = name == "first-letter" ? CssPseudoElement::kFirstLetter
                        : name == "before"     ? CssPseudoElement::kBefore
                                               : CssPseudoElement::kAfter;
        ++elementLike;
      } else if (!element && name == "link") {
        // CssReader replaces `:link` with the test `[href]`, and adds only one
        // test if the part repeats `:link`. docs/css.md explains when `[href]`
        // and `:link` differ.
        if (!link) {
          if (attributeTotal == attributes.size()) {
            sink.Drop(CssDropped::kSelectorOther, whole);
            return false;
          }
          attributes[attributeTotal] = CssAttribute{
              .name = "href", .value = {}, .test = CssAttributeTest::kPresent, .anyPrefix = false, .anyCase = false};
          ++attributeTotal;
          link = true;
        }
        ++classLike;
      } else if (!element && !brackets && name == "first-child") {
        compound.firstChild = true;
        ++classLike;
      } else {
        sink.Drop(element ? CssDropped::kSelectorPseudoElement : CssDropped::kSelectorPseudoClass,
                  ViewOf(text.subspan(colon, nameStart + name.size() - colon)));
        return false;
      }
      any = true;
    }
    if (!any) {
      sink.Drop(CssDropped::kSelectorOther, whole);
      return false;
    }
    classCount[compoundCount] = classTotal - classStart[compoundCount];
    attributeCount[compoundCount] = attributeTotal - attributeStart[compoundCount];
    ++compoundCount;
    wantPart = false;
  }
  if (compoundCount == 0 || wantPart) {
    sink.Drop(CssDropped::kSelectorOther, whole);
    return false;
  }
  for (std::size_t i = 0; i < compoundCount; ++i) {
    compounds[i].classes = std::span<const std::string_view>(classes).subspan(classStart[i], classCount[i]);
    compounds[i].attributes = std::span<const CssAttribute>(attributes).subspan(attributeStart[i], attributeCount[i]);
  }
  const CssSelector selector = {.compounds = std::span<const CssCompound>(compounds).first(compoundCount),
                                .pseudoElement = pseudoElement,
                                .specificity = (std::min<std::uint32_t>(ids, 255) << 16U) |
                                               (std::min<std::uint32_t>(classLike, 255) << 8U) |
                                               std::min<std::uint32_t>(elementLike, 255)};
  sink.handler.OnSelector(selector);
  return true;
}

std::size_t css::SelectorEnd(std::span<const char> text) noexcept {
  std::uint32_t depth = 0;
  char quote = 0;
  for (std::size_t at = 0; at < text.size(); ++at) {
    const char ch = text[at];
    if (quote != 0) {
      if (ch == '\\') {
        ++at;
      } else if (ch == quote) {
        quote = 0;
      }
    } else if (ch == '"' || ch == '\'') {
      quote = ch;
    } else if (ch == '(' || ch == '[') {
      ++depth;
    } else if (ch == ')' || ch == ']') {
      depth -= depth > 0 ? 1 : 0;
    } else if (ch == ',' && depth == 0) {
      return at;
    }
  }
  return text.size();
}

}  // namespace bn::epub
