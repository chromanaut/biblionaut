#include "epub/style_stack.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <string_view>
#include <utility>

#include "core/text.h"
#include "epub/css.h"
#include "epub/css_rules.h"
#include "epub/xml.h"

namespace bn::epub {

namespace {

// ---- The defaults for each element type ----

// How an element's default font size relates to its parent's.
enum class Step : std::uint8_t { kSame, kSmaller, kLarger, kTimes };

constexpr std::uint16_t kMono = 1U << 0U;          // Monospace text.
constexpr std::uint16_t kPre = 1U << 1U;           // White space as written.
constexpr std::uint16_t kCenter = 1U << 2U;        // Centered lines.
constexpr std::uint16_t kKeepWithNext = 1U << 3U;  // A heading.
constexpr std::uint16_t kBullets = 1U << 4U;       // A list whose items have bullets.
constexpr std::uint16_t kNumbers = 1U << 5U;       // A list whose items are numbered.
constexpr std::uint16_t kPage = 1U << 6U;          // `html` or `body`, whose margins are the page's.
constexpr std::uint16_t kNoAlign = 1U << 7U;       // `align` does not align the element's lines.
constexpr std::uint16_t kTerms = 1U << 8U;         // A list of terms and their descriptions.
constexpr std::uint16_t kNotShown = 1U << 9U;      // Content that a page cannot show. The stack counts it.
constexpr std::uint16_t kBordered = 1U << 10U;     // An `hr`, which has a border of `1px inset`.
constexpr std::uint16_t kQuoted = 1U << 11U;       // A `q`, which has quotes around its content.
constexpr std::uint16_t kHeaderCell = 1U << 12U;   // Centered lines, unless the element inherits an alignment.
constexpr std::uint16_t kNoIndent = 1U << 13U;     // No inherited first-line indent.
constexpr auto kItems = static_cast<std::uint16_t>(kBullets | kNumbers);  // A list of items.
constexpr auto kAnyList = static_cast<std::uint16_t>(kItems | kTerms);    // A list of either kind.

// Groups of the bits of TextStyle::bits.
constexpr auto kLines = static_cast<std::uint16_t>(kTextUnderline | kTextLineThrough);
constexpr auto kNotLines = static_cast<std::uint16_t>(~kLines);
constexpr auto kMoved = static_cast<std::uint16_t>(kTextRaised | kTextLowered);

struct Kind {
  std::string_view name;
  StyleDisplay display = StyleDisplay::kInline;
  std::uint16_t bits = 0;  // As TextStyle::bits.
  Step step = Step::kSame;
  std::uint16_t times = 1000;    // The font size for kTimes, in thousandths of the parent's.
  std::uint16_t marginEm = 0;    // The top and bottom margins, in thousandths of an em.
  std::uint8_t sidePx = 0;       // The left and right margins, in pixels.
  std::uint8_t leftPx = 0;       // An addition to the left margin, in pixels.
  std::uint8_t paddingLeft = 0;  // The left padding, in pixels.
  std::uint16_t flags = 0;
};

constexpr StyleDisplay kBlock = StyleDisplay::kBlock;
constexpr StyleDisplay kNone = StyleDisplay::kNone;

constexpr Kind Heading(std::string_view name, std::uint16_t times, std::uint16_t marginEm) noexcept {
  return {.name = name,
          .display = kBlock,
          .bits = kTextBold,
          .step = Step::kTimes,
          .times = times,
          .marginEm = marginEm,
          .flags = kKeepWithNext};
}

constexpr Kind List(std::string_view name, std::uint16_t which) noexcept {
  return {.name = name, .display = kBlock, .marginEm = 1000, .paddingLeft = 40, .flags = which};
}

constexpr Kind Verbatim(std::string_view name) noexcept {
  return {.name = name, .display = kBlock, .marginEm = 1000, .flags = static_cast<std::uint16_t>(kMono | kPre)};
}

// The defaults of HTML's elements, in the order of their names. They follow the
// section on rendering in the HTML Standard (THIRD_PARTY.md), as far as a
// bundle can store them. An element that is not in the list is inline, and has
// no other defaults.
//
// These elements differ from the standard on purpose:
//   - `math` and `rt` are not displayed, because Biblionaut cannot show
//     mathematics or ruby annotations.
//   - `col`, `colgroup`, `source`, and `track`, which hold no text, are not
//     displayed.
//   - `option` and `optgroup` are blocks, as in a list box, because a page
//     cannot open a drop-down list.
constexpr auto kKinds = std::to_array<Kind>({
    {.name = "address", .display = kBlock, .bits = kTextItalic},
    {.name = "area", .display = kNone},
    {.name = "article", .display = kBlock},
    {.name = "aside", .display = kBlock},
    {.name = "b", .bits = kTextBold},
    {.name = "base", .display = kNone},
    {.name = "basefont", .display = kNone},
    {.name = "big", .step = Step::kLarger},
    {.name = "blockquote", .display = kBlock, .marginEm = 1000, .sidePx = 40},
    {.name = "body", .display = kBlock, .flags = kPage},
    {.name = "caption", .display = kBlock, .flags = static_cast<std::uint16_t>(kCenter | kNoAlign)},
    {.name = "center", .display = kBlock, .flags = kCenter},
    {.name = "cite", .bits = kTextItalic},
    {.name = "code", .flags = kMono},
    {.name = "col", .display = kNone},
    {.name = "colgroup", .display = kNone},
    {.name = "datalist", .display = kNone},
    {.name = "dd", .display = kBlock, .leftPx = 40},
    {.name = "del", .bits = kTextLineThrough},
    {.name = "details", .display = kBlock},
    {.name = "dfn", .bits = kTextItalic},
    List("dir", kBullets),
    {.name = "div", .display = kBlock},
    {.name = "dl", .display = kBlock, .marginEm = 1000, .flags = kTerms},
    {.name = "dt", .display = kBlock},
    {.name = "em", .bits = kTextItalic},
    {.name = "fieldset", .display = kBlock},
    {.name = "figcaption", .display = kBlock},
    {.name = "figure", .display = kBlock, .marginEm = 1000, .sidePx = 40},
    {.name = "footer", .display = kBlock},
    {.name = "form", .display = kBlock},
    Heading("h1", 2000, 670),
    Heading("h2", 1500, 830),
    Heading("h3", 1170, 1000),
    Heading("h4", 1000, 1330),
    Heading("h5", 830, 1670),
    Heading("h6", 670, 2330),
    {.name = "head", .display = kNone},
    {.name = "header", .display = kBlock},
    {.name = "hgroup", .display = kBlock},
    {.name = "hr", .display = kBlock, .marginEm = 500, .flags = static_cast<std::uint16_t>(kNoAlign | kBordered)},
    {.name = "html", .display = kBlock, .flags = kPage},
    {.name = "i", .bits = kTextItalic},
    {.name = "ins", .bits = kTextUnderline},
    {.name = "kbd", .flags = kMono},
    {.name = "legend", .display = kBlock},
    {.name = "li", .display = StyleDisplay::kListItem},
    {.name = "link", .display = kNone},
    Verbatim("listing"),
    {.name = "main", .display = kBlock},
    {.name = "math", .display = kNone, .flags = kNotShown},
    List("menu", kBullets),
    {.name = "meta", .display = kNone},
    {.name = "nav", .display = kBlock},
    {.name = "noembed", .display = kNone},
    {.name = "noframes", .display = kNone},
    List("ol", kNumbers),
    {.name = "optgroup", .display = kBlock},
    {.name = "option", .display = kBlock},
    {.name = "p", .display = kBlock, .marginEm = 1000},
    {.name = "param", .display = kNone},
    Verbatim("plaintext"),
    Verbatim("pre"),
    {.name = "q", .flags = kQuoted},
    {.name = "rp", .display = kNone},
    {.name = "rt", .display = kNone, .flags = kNotShown},
    {.name = "s", .bits = kTextLineThrough},
    {.name = "samp", .flags = kMono},
    {.name = "script", .display = kNone},
    {.name = "section", .display = kBlock},
    {.name = "small", .step = Step::kSmaller},
    {.name = "source", .display = kNone},
    {.name = "strike", .bits = kTextLineThrough},
    {.name = "strong", .bits = kTextBold},
    {.name = "style", .display = kNone},
    {.name = "sub", .bits = kTextLowered, .step = Step::kSmaller},
    {.name = "summary", .display = kBlock},
    {.name = "sup", .bits = kTextRaised, .step = Step::kSmaller},
    {.name = "table", .display = kBlock, .flags = static_cast<std::uint16_t>(kNoAlign | kNoIndent)},
    {.name = "tbody", .display = kBlock},
    {.name = "td", .display = kBlock},
    {.name = "template", .display = kNone},
    {.name = "tfoot", .display = kBlock},
    {.name = "th", .display = kBlock, .bits = kTextBold, .flags = kHeaderCell},
    {.name = "thead", .display = kBlock},
    {.name = "title", .display = kNone},
    {.name = "tr", .display = kBlock},
    {.name = "track", .display = kNone},
    {.name = "tt", .flags = kMono},
    {.name = "u", .bits = kTextUnderline},
    List("ul", kBullets),
    {.name = "var", .bits = kTextItalic},
    Verbatim("xmp"),
});

constexpr bool InOrder() noexcept {
  for (std::size_t i = 1; i < kKinds.size(); ++i) {
    if (!(kKinds[i - 1].name < kKinds[i].name)) {
      return false;
    }
  }
  return true;
}
static_assert(InOrder(), "the elements are each once, in the order of their names");

constexpr std::size_t LongestName() noexcept {
  std::size_t longest = 0;
  for (const Kind& kind : kKinds) {
    longest = std::max(longest, kind.name.size());
  }
  return longest;
}
constexpr std::size_t kLongestName = LongestName();

// Returns the defaults for an element, by its name in any case.
const Kind& KindOf(std::string_view name) noexcept {
  static constexpr Kind kPlain{};
  if (name.empty() || name.size() > kLongestName) {
    return kPlain;
  }
  std::array<char, kLongestName> small{};
  std::ranges::transform(name, small.begin(), core::AsciiLower);
  const std::string_view wanted(small.data(), name.size());
  const auto found = std::ranges::lower_bound(kKinds, wanted, {}, &Kind::name);
  return found != kKinds.end() && found->name == wanted ? *found : kPlain;
}

// ---- Amounts ----

// Returns `a` divided by `b`, rounded to the nearest integer, and halves away
// from zero. `b` must be positive.
constexpr std::int64_t Over(std::int64_t a, std::int64_t b) noexcept {
  return a >= 0 ? (a + (b / 2)) / b : -((-a + (b / 2)) / b);
}

constexpr std::uint16_t AsSize(std::int64_t size) noexcept {
  return static_cast<std::uint16_t>(std::clamp<std::int64_t>(size, 0, 65535));
}

constexpr std::int16_t AsPart(std::int64_t part) noexcept {
  return static_cast<std::int16_t>(std::clamp<std::int64_t>(part, -32768, 32767));
}

// CSS's named font sizes, in thousandths of the reader's text size.
constexpr std::uint16_t NamedSize(CssKeyword name) noexcept {
  switch (name) {
    case CssKeyword::kXxSmall:
      return 563;  // 9 sixteenths.
    case CssKeyword::kXSmall:
      return 625;
    case CssKeyword::kSmall:
      return 813;  // 13 sixteenths.
    case CssKeyword::kLarge:
      return 1125;
    case CssKeyword::kXLarge:
      return 1500;
    case CssKeyword::kXxLarge:
      return 2000;
    default:
      return 1000;
  }
}

constexpr std::uint16_t Smaller(std::uint16_t size) noexcept { return AsSize(Over(std::int64_t{size} * 5, 6)); }
constexpr std::uint16_t Larger(std::uint16_t size) noexcept { return AsSize(Over(std::int64_t{size} * 6, 5)); }

// Converts a length from a sheet. An em is relative to `size` and a rem to
// `root`, both in thousandths of the reader's text size.
StyleLength AsLength(const CssValue& value, std::uint16_t size, std::uint16_t root) noexcept {
  StyleLength length;
  const std::int64_t number = value.number;
  switch (value.unit) {
    case CssUnit::kPx:
    case CssUnit::kNumber:  // Always zero, because other numbers need a unit.
      length.px = AsPart(Over(number * 8, 1000));
      break;
    case CssUnit::kEm:
      length.em = AsPart(Over(number * size * 64, 1'000'000));
      break;
    case CssUnit::kRem:
      length.em = AsPart(Over(number * root * 64, 1'000'000));
      break;
    case CssUnit::kPercent:
      length.percent = AsPart(Over(number * 64, 1000));
      break;
  }
  return length;
}

// Converts a `letter-spacing` to thousandths of the reader's text size. An em
// is relative to `size` and a rem to `root`. CssReader reports no percentage.
std::int16_t AsLetterSpacing(const CssValue& value, std::uint16_t size, std::uint16_t root) noexcept {
  const std::int64_t number = value.number;
  switch (value.unit) {
    case CssUnit::kEm:
      return AsPart(Over(number * size, 1000));
    case CssUnit::kRem:
      return AsPart(Over(number * root, 1000));
    case CssUnit::kPx:
    case CssUnit::kNumber:  // Always zero, because other numbers need a unit.
      return AsPart(Over(number, 16));
    case CssUnit::kPercent:
      break;
  }
  return 0;
}

constexpr StyleLength Pixels(std::int64_t pixels) noexcept { return {.em = 0, .px = AsPart(pixels * 8), .percent = 0}; }

// Converts thousandths of an em for text of this size.
constexpr StyleLength Ems(std::int64_t thousandths, std::uint16_t size) noexcept {
  return {.em = AsPart(Over(thousandths * size * 64, 1'000'000)), .px = 0, .percent = 0};
}

// ---- Reading the declarations ----

bool Is(const CssStyle& style, CssProperty property, CssKeyword keyword) noexcept {
  return style.Has(property) && style[property].kind == CssValue::Kind::kKeyword && style[property].keyword == keyword;
}

bool IsLength(const CssStyle& style, CssProperty property) noexcept {
  return style.Has(property) && style[property].kind == CssValue::Kind::kLength;
}

// Returns whether the book places the element far to the left of the page, as
// some books do with the text alternative of an illustration. Only an absolute
// position with a very large offset counts, because an element with a smaller
// offset or a percentage may be visible.
bool OffPage(const CssStyle& style) noexcept {
  if (!Is(style, CssProperty::kPosition, CssKeyword::kAbsolute) || !IsLength(style, CssProperty::kLeft)) {
    return false;
  }
  const CssValue& left = style[CssProperty::kLeft];
  // CSS lengths are in thousandths of their unit.
  return ((left.unit == CssUnit::kEm || left.unit == CssUnit::kRem) && left.number <= -100'000) ||
         (left.unit == CssUnit::kPx && left.number <= -2'048'000);
}

StyleAlign AsAlign(CssKeyword keyword) noexcept {
  switch (keyword) {
    case CssKeyword::kLeft:
      return StyleAlign::kLeft;
    case CssKeyword::kRight:
      return StyleAlign::kRight;
    case CssKeyword::kCenter:
      return StyleAlign::kCenter;
    case CssKeyword::kJustify:
      return StyleAlign::kJustify;
    case CssKeyword::kStart:
      return StyleAlign::kStart;
    case CssKeyword::kEnd:
      return StyleAlign::kEnd;
    default:
      return StyleAlign::kUnset;
  }
}

StyleMarker AsMarker(CssKeyword keyword) noexcept {
  switch (keyword) {
    case CssKeyword::kNone:
      return StyleMarker::kNone;
    case CssKeyword::kCircle:
      return StyleMarker::kCircle;
    case CssKeyword::kSquare:
      return StyleMarker::kSquare;
    case CssKeyword::kDecimal:
      return StyleMarker::kDecimal;
    case CssKeyword::kDecimalLeadingZero:
      return StyleMarker::kDecimalLeadingZero;
    case CssKeyword::kLowerAlpha:
      return StyleMarker::kLowerAlpha;
    case CssKeyword::kUpperAlpha:
      return StyleMarker::kUpperAlpha;
    case CssKeyword::kLowerRoman:
      return StyleMarker::kLowerRoman;
    case CssKeyword::kUpperRoman:
      return StyleMarker::kUpperRoman;
    default:
      return StyleMarker::kDisc;
  }
}

// The values of the attributes `align` and `type`. HTML distinguishes the case
// of the letters in kNumberTypes, and ignores it in the other words.
struct AlignWord {
  std::string_view word;
  StyleAlign align;
};
constexpr std::array<AlignWord, 4> kAlignWords = {{{"left", StyleAlign::kLeft},
                                                   {"right", StyleAlign::kRight},
                                                   {"center", StyleAlign::kCenter},
                                                   {"justify", StyleAlign::kJustify}}};
struct MarkerWord {
  std::string_view word;
  StyleMarker marker;
};
constexpr std::array<MarkerWord, 5> kNumberTypes = {{{"1", StyleMarker::kDecimal},
                                                     {"a", StyleMarker::kLowerAlpha},
                                                     {"A", StyleMarker::kUpperAlpha},
                                                     {"i", StyleMarker::kLowerRoman},
                                                     {"I", StyleMarker::kUpperRoman}}};
constexpr std::array<MarkerWord, 3> kBulletTypes = {
    {{"disc", StyleMarker::kDisc}, {"circle", StyleMarker::kCircle}, {"square", StyleMarker::kSquare}}};

// The attributes that the stack reads, as indexes into kAskedNames.
constexpr std::size_t kAskHidden = 0;
constexpr std::size_t kAskXmlLang = 1;
constexpr std::size_t kAskLang = 2;
constexpr std::size_t kAskAlign = 3;
constexpr std::size_t kAskType = 4;
constexpr std::size_t kAskDir = 5;
constexpr std::array<std::string_view, 6> kAskedNames = {"hidden", "xml:lang", "lang", "align", "type", "dir"};

// The values of those attributes for one element.
struct Asked {
  std::array<std::string_view, kAskedNames.size()> values;
  std::uint8_t has = 0;

  bool Has(std::size_t which) const noexcept { return ((std::uint32_t{has} >> which) & 1U) != 0; }
};

Asked AskedOf(const XmlAttributes& attributes) noexcept {
  Asked asked;
  for (std::size_t i = 0; i < attributes.Count(); ++i) {
    const std::string_view name = attributes.Name(i);
    for (std::size_t which = 0; which < kAskedNames.size(); ++which) {
      if (name == kAskedNames[which] && !asked.Has(which)) {
        asked.values[which] = attributes.Value(i);
        asked.has = static_cast<std::uint8_t>(asked.has | (1U << which));
      }
    }
  }
  return asked;
}

// Sets one bit of a text style, and records whether the book declared it.
void SetBit(TextStyle& text, std::uint16_t bit, bool on, bool book) noexcept {
  const auto others = static_cast<std::uint16_t>(~bit);
  text.bits = static_cast<std::uint16_t>(on ? text.bits | bit : text.bits & others);
  text.fromBook = static_cast<std::uint16_t>(book ? text.fromBook | bit : text.fromBook & others);
}

// Returns the transform for a `text-transform` other than `inherit`.
StyleTransform TransformDeclared(CssKeyword keyword) noexcept {
  switch (keyword) {
    case CssKeyword::kUppercase:
      return StyleTransform::kUppercase;
    case CssKeyword::kLowercase:
      return StyleTransform::kLowercase;
    case CssKeyword::kCapitalize:
      return StyleTransform::kCapitalize;
    default:
      return StyleTransform::kNone;
  }
}

// Returns the direction in which `position: relative` moves an element: 1 for
// up, -1 for down, and 0 for no move. `bottom` counts only if `top` is `auto`.
// A percentage counts as `auto`, as in a browser, because it is relative to the
// height of the block, which depends on the block's content. `inherit` counts
// as the initial value, because the stack does not store the parent's position
// (StyleStack::SetTextOf() counts it).
int OffsetOf(const CssStyle& style) noexcept {
  if (!Is(style, CssProperty::kPosition, CssKeyword::kRelative)) {
    return 0;
  }
  const auto isLength = [&style](CssProperty side) {
    return IsLength(style, side) && style[side].unit != CssUnit::kPercent;
  };
  std::int32_t up = 0;
  if (isLength(CssProperty::kTop)) {
    up = -style[CssProperty::kTop].number;
  } else if (isLength(CssProperty::kBottom)) {
    up = style[CssProperty::kBottom].number;
  }
  if (up > 0) {
    return 1;
  }
  return up < 0 ? -1 : 0;
}

// Applies the book's declarations for an element, or for its first letter, to
// `text`. `outside` is the text style that `text` inherits from, for `inherit`
// and relative sizes. `inLine` is whether `vertical-align` and
// `position: relative` can raise or lower the text. `root` is the font size for
// a rem.
void SetText(const CssStyle& style, const TextStyle& outside, bool inLine, std::uint16_t root,
             TextStyle& text) noexcept {
  if (style.Has(CssProperty::kFontSize)) {
    const CssValue& value = style[CssProperty::kFontSize];
    const std::int64_t base = outside.size;
    if (value.kind == CssValue::Kind::kLength) {
      const std::int64_t number = value.number;
      switch (value.unit) {
        case CssUnit::kEm:
          text.size = AsSize(Over(base * number, 1000));
          break;
        case CssUnit::kPercent:
          text.size = AsSize(Over(base * number, 100'000));
          break;
        case CssUnit::kRem:
          text.size = AsSize(Over(std::int64_t{root} * number, 1000));
          break;
        case CssUnit::kPx:
        case CssUnit::kNumber:
          text.size = AsSize(Over(number, 16));
          break;
      }
    } else if (value.keyword == CssKeyword::kSmaller) {
      text.size = Smaller(outside.size);
    } else if (value.keyword == CssKeyword::kLarger) {
      text.size = Larger(outside.size);
    } else if (value.keyword == CssKeyword::kInherit) {
      text.size = outside.size;
    } else {
      text.size = NamedSize(value.keyword);  // `initial` is `medium`.
    }
    text.sizeFromBook = true;
  }
  if (style.Has(CssProperty::kFontWeight)) {
    const CssValue& value = style[CssProperty::kFontWeight];
    const bool bold = value.kind == CssValue::Kind::kLength ? value.number >= 600'000
                      : value.keyword == CssKeyword::kInherit
                          ? (outside.bits & kTextBold) != 0
                          : value.keyword == CssKeyword::kBold || value.keyword == CssKeyword::kBolder;
    SetBit(text, kTextBold, bold, true);
  }
  if (style.Has(CssProperty::kFontStyle)) {
    const CssKeyword keyword = style[CssProperty::kFontStyle].keyword;
    const bool italic = keyword == CssKeyword::kInherit
                            ? (outside.bits & kTextItalic) != 0
                            : keyword == CssKeyword::kItalic || keyword == CssKeyword::kOblique;
    SetBit(text, kTextItalic, italic, true);
  }
  if (style.Has(CssProperty::kFontVariant)) {
    const CssKeyword keyword = style[CssProperty::kFontVariant].keyword;
    const bool small =
        keyword == CssKeyword::kInherit ? (outside.bits & kTextSmallCaps) != 0 : keyword == CssKeyword::kSmallCaps;
    SetBit(text, kTextSmallCaps, small, true);
  }
  if (style.Has(CssProperty::kFontVariantNumeric)) {
    const CssKeyword keyword = style[CssProperty::kFontVariantNumeric].keyword;
    const bool oldstyle = keyword == CssKeyword::kInherit ? (outside.bits & kTextOldstyleFigures) != 0
                                                          : keyword == CssKeyword::kOldstyleNums;
    SetBit(text, kTextOldstyleFigures, oldstyle, true);
  }
  // In CSS, an element cannot remove a line that an ancestor draws.
  if (Is(style, CssProperty::kTextDecoration, CssKeyword::kUnderline)) {
    SetBit(text, kTextUnderline, true, true);
  } else if (Is(style, CssProperty::kTextDecoration, CssKeyword::kLineThrough)) {
    SetBit(text, kTextLineThrough, true, true);
  }
  if (inLine && style.Has(CssProperty::kVerticalAlign)) {
    const CssValue& value = style[CssProperty::kVerticalAlign];
    const bool length = value.kind == CssValue::Kind::kLength;
    bool raised = false;
    bool lowered = false;
    if (length) {
      raised = value.number > 0;
      lowered = value.number < 0;
    } else {
      raised = value.keyword == CssKeyword::kSuper || value.keyword == CssKeyword::kTop ||
               value.keyword == CssKeyword::kTextTop;
      lowered = value.keyword == CssKeyword::kSub || value.keyword == CssKeyword::kBottom ||
                value.keyword == CssKeyword::kTextBottom;
    }
    if (!raised && !lowered) {
      // `baseline`, `middle`, `initial`, `inherit`, and a length of zero leave
      // the text at the parent's height, because CSS aligns an element with the
      // baseline of its parent, and not of the line.
      raised = (outside.bits & kTextRaised) != 0;
      lowered = (outside.bits & kTextLowered) != 0;
    }
    SetBit(text, kTextRaised, raised, true);
    SetBit(text, kTextLowered, lowered, true);
  }
  if (const int moved = inLine ? OffsetOf(style) : 0; moved != 0) {
    // The offset moves the text one step. A move up brings lowered text back to
    // the baseline, and raises other text. A move down does the opposite.
    const std::uint16_t toward = moved > 0 ? kTextRaised : kTextLowered;
    const std::uint16_t away = moved > 0 ? kTextLowered : kTextRaised;
    if ((text.bits & away) != 0) {
      SetBit(text, away, false, true);
    } else {
      SetBit(text, toward, true, true);
    }
  }
  if (style.Has(CssProperty::kTextTransform)) {
    const CssKeyword keyword = style[CssProperty::kTextTransform].keyword;
    text.transform = keyword == CssKeyword::kInherit ? outside.transform : TransformDeclared(keyword);
  }
  if (style.Has(CssProperty::kLetterSpacing)) {
    const CssValue& value = style[CssProperty::kLetterSpacing];
    if (value.kind == CssValue::Kind::kLength) {
      // An em is relative to the element's own size, which is set above.
      text.letterSpacing = AsLetterSpacing(value, text.size, root);
    } else {
      text.letterSpacing = value.keyword == CssKeyword::kInherit ? outside.letterSpacing : std::int16_t{0};
    }
  }
  if (style.Has(CssProperty::kFontFamily)) {
    const CssValue& value = style[CssProperty::kFontFamily];
    if (value.kind == CssValue::Kind::kFamilies) {
      text.family = value.familyClass;
      text.familyKey = static_cast<std::uint32_t>(value.number);
    } else {
      text.familyKey = value.keyword == CssKeyword::kInherit ? outside.familyKey : 0;
      text.family = value.keyword == CssKeyword::kInherit ? outside.family : CssFamilyClass::kUnset;
    }
    text.familyFromBook = true;
  }
}

// Returns the quote that changes the nesting of quotations as `quote` does, but
// shows no mark, for an element whose text is hidden.
StyleQuote WithoutMark(StyleQuote quote) noexcept {
  switch (quote) {
    case StyleQuote::kOpen:
      return StyleQuote::kNoOpen;
    case StyleQuote::kClose:
      return StyleQuote::kNoClose;
    default:
      return quote;
  }
}

// Returns what a `::before` or an `::after` generates. `property` is
// kBeforeContent or kAfterContent. Returns `given` if the book declares no
// `content`, or `inherit`.
StyleQuote GeneratedOf(const CssStyle& style, CssProperty property, StyleQuote given) noexcept {
  if (!style.Has(property)) {
    return given;
  }
  switch (style[property].keyword) {
    case CssKeyword::kOpenQuote:
      return StyleQuote::kOpen;
    case CssKeyword::kCloseQuote:
      return StyleQuote::kClose;
    case CssKeyword::kNoOpenQuote:
      return StyleQuote::kNoOpen;
    case CssKeyword::kNoCloseQuote:
      return StyleQuote::kNoClose;
    case CssKeyword::kInherit:
      return given;
    default:
      return StyleQuote::kNone;  // `none`, `normal`, and `initial`.
  }
}

constexpr std::array<CssProperty, 4> kMargins = {CssProperty::kMarginTop, CssProperty::kMarginRight,
                                                 CssProperty::kMarginBottom, CssProperty::kMarginLeft};
constexpr std::array<CssProperty, 4> kPaddings = {CssProperty::kPaddingTop, CssProperty::kPaddingRight,
                                                  CssProperty::kPaddingBottom, CssProperty::kPaddingLeft};

// The flags of a level.
constexpr std::uint16_t kHidden = 1U << 0U;  // The element and its descendants are not displayed.
constexpr std::uint16_t kFamilyFromBook = 1U << 1U;
constexpr std::uint16_t kSizeFromBook = 1U << 2U;
constexpr std::uint16_t kAlignFromBook = 1U << 3U;
constexpr std::uint16_t kHasIndent = 1U << 4U;
constexpr std::uint16_t kIndentFromBook = 1U << 5U;
constexpr std::uint16_t kLineFromBook = 1U << 6U;
constexpr std::uint16_t kMarkerFromBook = 1U << 7U;
constexpr std::uint16_t kRightToLeft = 1U << 8U;
constexpr std::uint16_t kSpacesAsWritten = 1U << 9U;  // StyleWhiteSpace::kAsWritten.
constexpr std::uint16_t kInList = 1U << 10U;          // The element is a list of any kind, or inside one.
constexpr std::uint16_t kNoQuotes = 1U << 11U;        // `quotes: none`.
// The quotation mark after the element's content: a StyleQuote, in three bits.
constexpr unsigned kAfterShift = 12;
constexpr std::uint16_t kAfterMask = 7U << kAfterShift;
static_assert(std::to_underlying(StyleQuote::kNoClose) <= 7);
constexpr std::uint16_t kLineEndsAsWritten = 1U << 15U;  // StyleWhiteSpace::kLineEnds.

// A level's `bits` holds the bits of the text style (kTextBits), then the
// transform in two bits, and then the two bits that hide text and pictures.
constexpr unsigned kTransformShift = 8;
constexpr std::uint16_t kTransformMask = 3U << kTransformShift;
static_assert(kTextBits < (1U << kTransformShift) && std::to_underlying(StyleTransform::kCapitalize) <= 3);
constexpr std::uint16_t kInvisible = 1U << 10U;    // ElementStyle::invisible.
constexpr std::uint16_t kTransparent = 1U << 11U;  // ElementStyle::transparent.
constexpr std::uint16_t kHiding = unsigned{kInvisible} | unsigned{kTransparent};

std::uint16_t LevelBits(const ElementStyle& said) noexcept {
  return static_cast<std::uint16_t>(said.text.bits |
                                    (unsigned{std::to_underlying(said.text.transform)} << kTransformShift) |
                                    (said.invisible ? kInvisible : 0U) | (said.transparent ? kTransparent : 0U));
}

StyleTransform TransformOf(std::uint16_t levelBits) noexcept {
  return static_cast<StyleTransform>((unsigned{levelBits} & kTransformMask) >> kTransformShift);
}

std::uint16_t WhiteSpaceFlag(StyleWhiteSpace whiteSpace) noexcept {
  switch (whiteSpace) {
    case StyleWhiteSpace::kCollapsed:
      return 0;
    case StyleWhiteSpace::kLineEnds:
      return kLineEndsAsWritten;
    case StyleWhiteSpace::kAsWritten:
      return kSpacesAsWritten;
  }
  return 0;
}

StyleWhiteSpace WhiteSpaceOf(std::uint16_t flags) noexcept {
  if ((flags & kSpacesAsWritten) != 0) {
    return StyleWhiteSpace::kAsWritten;
  }
  return (flags & kLineEndsAsWritten) != 0 ? StyleWhiteSpace::kLineEnds : StyleWhiteSpace::kCollapsed;
}

// Returns the setting for a `white-space` other than `inherit`.
StyleWhiteSpace WhiteSpaceDeclared(CssKeyword keyword) noexcept {
  switch (keyword) {
    case CssKeyword::kPre:
    case CssKeyword::kPreWrap:
    case CssKeyword::kBreakSpaces:
      return StyleWhiteSpace::kAsWritten;
    case CssKeyword::kPreLine:
      return StyleWhiteSpace::kLineEnds;
    default:
      return StyleWhiteSpace::kCollapsed;  // `normal`, `nowrap`, and `initial`.
  }
}

}  // namespace

// The record of an open element: the values that its children inherit, and what
// the element generates after its content.
struct StyleStack::Level {
  std::uint16_t size = 1000;
  std::uint16_t bits = 0;
  std::uint16_t fromBook = 0;
  std::uint16_t lineMultiple = 0;
  StyleLength lineLength;
  StyleLength indent;
  std::uint16_t familyLow = 0;
  std::uint16_t familyHigh = 0;
  std::uint8_t family = 0;
  std::uint8_t language = 0;
  std::uint8_t align = 0;
  std::uint8_t marker = std::to_underlying(StyleMarker::kDisc);
  std::uint8_t lineKind = 0;
  std::uint8_t lists = 0;  // As StyleStack::Lists() returns it.
  std::uint16_t flags = 0;
  std::int16_t letterSpacing = 0;
};

// The element that is opening, for the parts of Open().
struct StyleStack::Opening {
  const Kind& kind;        // The defaults for its type.
  const CssStyle& style;   // The book's declarations.
  const Level& outside;    // The values that it inherits.
  Asked asked;             // Its attributes. Empty inside an element that is not displayed.
  bool inLine = false;     // Whether it is inline.
  bool kept = false;       // Whether the stack has memory to store it.
  std::uint8_t lists = 0;  // As StyleStack::Lists() returns it.
};

const char* StyleLeftOutName(StyleLeftOut kind) noexcept {
  switch (kind) {
    case StyleLeftOut::kTooDeep:
      return "element nested too deep";
    case StyleLeftOut::kPageMargin:
      return "page margin or padding";
    case StyleLeftOut::kInheritOfOwn:
      return "inherit on a non-inherited property";
    case StyleLeftOut::kLanguage:
      return "language tag that does not fit";
    case StyleLeftOut::kNotShown:
      return "mathematics or ruby annotation";
    case StyleLeftOut::kNowrap:
      return "white-space nowrap";
  }
  return "?";
}

const char* StyleWhiteSpaceName(StyleWhiteSpace whiteSpace) noexcept {
  switch (whiteSpace) {
    case StyleWhiteSpace::kCollapsed:
      return "collapsed";
    case StyleWhiteSpace::kLineEnds:
      return "line ends as written";
    case StyleWhiteSpace::kAsWritten:
      return "as written";
  }
  return "?";
}

const char* StyleTransformName(StyleTransform transform) noexcept {
  switch (transform) {
    case StyleTransform::kNone:
      return "none";
    case StyleTransform::kUppercase:
      return "uppercase";
    case StyleTransform::kLowercase:
      return "lowercase";
    case StyleTransform::kCapitalize:
      return "capitalize";
  }
  return "?";
}

const char* StyleQuoteName(StyleQuote quote) noexcept {
  switch (quote) {
    case StyleQuote::kNone:
      return "none";
    case StyleQuote::kOpen:
      return "open-quote";
    case StyleQuote::kClose:
      return "close-quote";
    case StyleQuote::kNoOpen:
      return "no-open-quote";
    case StyleQuote::kNoClose:
      return "no-close-quote";
  }
  return "?";
}

const char* StyleDisplayName(StyleDisplay display) noexcept {
  switch (display) {
    case StyleDisplay::kNone:
      return "none";
    case StyleDisplay::kInline:
      return "inline";
    case StyleDisplay::kBlock:
      return "block";
    case StyleDisplay::kListItem:
      return "list-item";
  }
  return "?";
}

const char* StyleAlignName(StyleAlign align) noexcept {
  switch (align) {
    case StyleAlign::kUnset:
      return "unset";
    case StyleAlign::kLeft:
      return "left";
    case StyleAlign::kRight:
      return "right";
    case StyleAlign::kCenter:
      return "center";
    case StyleAlign::kJustify:
      return "justify";
    case StyleAlign::kStart:
      return "start";
    case StyleAlign::kEnd:
      return "end";
  }
  return "?";
}

const char* StyleMarkerName(StyleMarker marker) noexcept {
  switch (marker) {
    case StyleMarker::kNone:
      return "none";
    case StyleMarker::kDisc:
      return "disc";
    case StyleMarker::kCircle:
      return "circle";
    case StyleMarker::kSquare:
      return "square";
    case StyleMarker::kDecimal:
      return "decimal";
    case StyleMarker::kDecimalLeadingZero:
      return "decimal-leading-zero";
    case StyleMarker::kLowerAlpha:
      return "lower-alpha";
    case StyleMarker::kUpperAlpha:
      return "upper-alpha";
    case StyleMarker::kLowerRoman:
      return "lower-roman";
    case StyleMarker::kUpperRoman:
      return "upper-roman";
  }
  return "?";
}

StyleStack::StyleStack(std::span<std::uint8_t> memory) noexcept {
  static_assert(sizeof(Level) == kLevelBytes, "a level is as large as the header says");
  if (memory.size() >= kLanguagesBytes + kLevelBytes) {
    tags_ = memory.data();
    memory_ = memory.subspan(kLanguagesBytes).data();
    levels_ = (memory.size() - kLanguagesBytes) / kLevelBytes;
  }
}

void StyleStack::Begin() noexcept {
  // Open() sets rootSize_ when the root element opens.
  depth_ = 0;
  languages_ = 0;
  hiddenFrom_ = kNotHidden;
  leftOut_ = {};
}

StyleStack::Level StyleStack::Load(std::size_t index) const noexcept {
  Level level;
  std::memcpy(&level, memory_ + (index * kLevelBytes), kLevelBytes);
  return level;
}

void StyleStack::Store(std::size_t index, const Level& level) noexcept {
  std::memcpy(memory_ + (index * kLevelBytes), &level, kLevelBytes);
}

StyleStack::Level StyleStack::Outside() const noexcept {
  const std::size_t kept = std::min(depth_, levels_);
  return kept == 0 ? Level{} : Load(kept - 1);
}

StyleStack::Level StyleStack::At(std::size_t index) const noexcept {
  const std::size_t kept = std::min(depth_, levels_);
  return kept == 0 || index >= depth_ ? Level{} : Load(std::min(index, kept - 1));
}

void StyleStack::Inherit(const Level& level, ElementStyle& said) noexcept {
  said.text.bits = static_cast<std::uint16_t>(level.bits & kTextBits);
  said.text.transform = TransformOf(level.bits);
  said.text.fromBook = level.fromBook;
  said.text.familyKey = level.familyLow | (std::uint32_t{level.familyHigh} << 16U);
  said.text.family = static_cast<CssFamilyClass>(level.family);
  said.text.familyFromBook = (level.flags & kFamilyFromBook) != 0;
  said.text.language = level.language;
  said.text.letterSpacing = level.letterSpacing;
  said.text.size = level.size;
  said.text.sizeFromBook = (level.flags & kSizeFromBook) != 0;
  said.align = static_cast<StyleAlign>(level.align);
  said.alignFromBook = (level.flags & kAlignFromBook) != 0;
  said.hasIndent = (level.flags & kHasIndent) != 0;
  said.indent = level.indent;
  said.indentFromBook = (level.flags & kIndentFromBook) != 0;
  said.lineHeight.kind = static_cast<StyleLineHeight::Kind>(level.lineKind);
  said.lineHeight.multiple = level.lineMultiple;
  said.lineHeight.length = level.lineLength;
  said.lineHeightFromBook = (level.flags & kLineFromBook) != 0;
  said.marker = static_cast<StyleMarker>(level.marker);
  said.markerFromBook = (level.flags & kMarkerFromBook) != 0;
  said.rightToLeft = (level.flags & kRightToLeft) != 0;
  said.whiteSpace = WhiteSpaceOf(level.flags);
  said.invisible = (level.bits & kInvisible) != 0;
  said.transparent = (level.bits & kTransparent) != 0;
  said.noQuotes = (level.flags & kNoQuotes) != 0;
}

void StyleStack::Passes(std::size_t index, ElementStyle& said) const noexcept { Inherit(At(index), said); }

std::uint8_t StyleStack::Lists(std::size_t index) const noexcept { return At(index).lists; }

bool StyleStack::ShowsText(std::size_t index) const noexcept {
  const Level level = At(index);
  return level.size != 0 && (level.bits & kHiding) == 0;
}

bool StyleStack::ShowsPictures(std::size_t index) const noexcept { return (At(index).bits & kHiding) == 0; }

StyleQuote StyleStack::After(std::size_t index) const noexcept {
  // An element that is too deep to store generates nothing. The deepest stored
  // element must not generate its own close quote here, for another element.
  if (index >= std::min(depth_, levels_)) {
    return StyleQuote::kNone;
  }
  return static_cast<StyleQuote>((unsigned{Load(index).flags} & kAfterMask) >> kAfterShift);
}

std::string_view StyleStack::Language(std::uint8_t language) const noexcept {
  if (language == 0 || language > languages_) {
    return {};
  }
  const std::uint8_t* tag = tags_ + ((language - 1U) * (kMaxLanguageBytes + 1));
  // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): reads the bytes as characters.
  return {reinterpret_cast<const char*>(tag + 1), tag[0]};
}

std::uint8_t StyleStack::LanguageOf(std::string_view tag, std::uint8_t outside) noexcept {
  for (std::size_t i = 1; i <= languages_; ++i) {
    ++work_;
    const std::string_view known = Language(static_cast<std::uint8_t>(i));
    if (core::SameButForCase(known, tag)) {
      return static_cast<std::uint8_t>(i);
    }
  }
  if (tags_ == nullptr || languages_ == kMaxLanguages || tag.size() > kMaxLanguageBytes) {
    Count(StyleLeftOut::kLanguage);
    return outside;
  }
  std::uint8_t* kept = tags_ + (languages_ * (kMaxLanguageBytes + 1));
  kept[0] = static_cast<std::uint8_t>(tag.size());
  std::memcpy(kept + 1, tag.data(), tag.size());
  return static_cast<std::uint8_t>(++languages_);
}

bool StyleStack::CountInherit(const CssStyle& style, CssProperty property) noexcept {
  if (!Is(style, property, CssKeyword::kInherit)) {
    return false;
  }
  Count(StyleLeftOut::kInheritOfOwn);
  return true;
}

StyleDisplay StyleStack::DisplayOf(const Opening& opening) noexcept {
  const CssStyle& style = opening.style;
  if (CountInherit(style, CssProperty::kDisplay) || !style.Has(CssProperty::kDisplay)) {
    return opening.kind.display;
  }
  switch (style[CssProperty::kDisplay].keyword) {
    case CssKeyword::kBlock:
      return StyleDisplay::kBlock;
    case CssKeyword::kInline:
    case CssKeyword::kInitial:  // The property's initial value.
      return StyleDisplay::kInline;
    case CssKeyword::kListItem:
      return StyleDisplay::kListItem;
    case CssKeyword::kNone:
      return StyleDisplay::kNone;
    default:
      return opening.kind.display;  // `inline-block`.
  }
}

void StyleStack::OpenHidden(const Opening& opening) noexcept {
  if (opening.kept) {
    // The element generates nothing, so clear the close quote that the level
    // copied from the parent.
    Level level = opening.outside;
    level.flags = static_cast<std::uint16_t>((unsigned{level.flags} | kHidden) & ~unsigned{kAfterMask});
    Store(depth_, level);
  } else if (hiddenFrom_ == kNotHidden) {
    hiddenFrom_ = depth_;
  }
  ++depth_;
}

void StyleStack::SetTextOf(const Opening& opening, TextStyle& text) noexcept {
  const Kind& kind = opening.kind;
  const CssStyle& style = opening.style;
  const Level& outside = opening.outside;
  const Asked& asked = opening.asked;
  const bool inLine = opening.inLine;
  const TextStyle before = text;
  if (!inLine) {
    // A block begins new lines, in which no text is raised or lowered yet.
    SetBit(text, kTextRaised, false, false);
    SetBit(text, kTextLowered, false, false);
  }
  switch (kind.step) {
    case Step::kSame:
      break;
    case Step::kSmaller:
      text.size = Smaller(outside.size);
      break;
    case Step::kLarger:
      text.size = Larger(outside.size);
      break;
    case Step::kTimes:
      text.size = AsSize(Over(std::int64_t{outside.size} * kind.times, 1000));
      break;
  }
  // Any `text-decoration` that the book declares for the element replaces the
  // default lines of its type, such as the underline of `ins`.
  const std::uint16_t given =
      style.Has(CssProperty::kTextDecoration) ? static_cast<std::uint16_t>(kind.bits & kNotLines) : kind.bits;
  for (const std::uint16_t bit : {kTextBold, kTextItalic, kTextUnderline, kTextLineThrough}) {
    if ((given & bit) != 0 && (text.bits & bit) == 0) {
      SetBit(text, bit, true, false);
    }
  }
  if (inLine && (kind.bits & kMoved) != 0) {
    SetBit(text, kTextRaised, (kind.bits & kTextRaised) != 0, false);
    SetBit(text, kTextLowered, (kind.bits & kTextLowered) != 0, false);
  }
  if ((kind.flags & kMono) != 0) {
    text.family = CssFamilyClass::kMono;
    text.familyFromBook = false;
    text.familyKey = 0;
  }
  SetText(style, before, inLine, depth_ == 0 ? std::uint16_t{1000} : rootSize_, text);
  for (const CssProperty placing :
       {CssProperty::kPosition, CssProperty::kTop, CssProperty::kBottom, CssProperty::kLeft}) {
    CountInherit(style, placing);  // OffPage() and OffsetOf() do not count it.
  }
  if (asked.Has(kAskXmlLang) || asked.Has(kAskLang)) {
    const std::string_view tag = asked.values[asked.Has(kAskXmlLang) ? kAskXmlLang : kAskLang];
    text.language = tag.empty() ? std::uint8_t{0} : LanguageOf(tag, outside.language);
  }
}

void StyleStack::SetAlign(const Opening& opening, ElementStyle& said) noexcept {
  const Asked& asked = opening.asked;
  if ((opening.kind.flags & kCenter) != 0) {
    said.align = StyleAlign::kCenter;
    said.alignFromBook = false;
  }
  if ((opening.kind.flags & kHeaderCell) != 0) {
    // HTML centers a header cell only if its parent has the initial value of
    // `text-align`. Otherwise the cell inherits the alignment.
    const auto around = static_cast<StyleAlign>(opening.outside.align);
    if (around == StyleAlign::kUnset || around == StyleAlign::kStart) {
      said.align = StyleAlign::kCenter;
      said.alignFromBook = false;
    }
  }
  if (!opening.inLine && (opening.kind.flags & kNoAlign) == 0 && asked.Has(kAskAlign)) {
    for (const AlignWord& known : kAlignWords) {
      if (core::SameButForCase(asked.values[kAskAlign], known.word)) {
        said.align = known.align;
        said.alignFromBook = true;
      }
    }
  }
  if (opening.style.Has(CssProperty::kTextAlign)) {
    const CssKeyword keyword = opening.style[CssProperty::kTextAlign].keyword;
    said.align = keyword == CssKeyword::kInherit ? static_cast<StyleAlign>(opening.outside.align) : AsAlign(keyword);
    said.alignFromBook = true;
  }
}

void StyleStack::SetIndent(const Opening& opening, ElementStyle& said) const noexcept {
  if ((opening.kind.flags & kNoIndent) != 0 && !Is(opening.style, CssProperty::kTextIndent, CssKeyword::kInherit)) {
    said.indent = {};
    said.hasIndent = false;
    said.indentFromBook = false;
  }
  if (!opening.style.Has(CssProperty::kTextIndent)) {
    return;
  }
  const CssValue& value = opening.style[CssProperty::kTextIndent];
  if (value.kind == CssValue::Kind::kLength) {
    said.indent = AsLength(value, said.text.size, rootSize_);
  } else if (value.keyword != CssKeyword::kInherit) {
    said.indent = {};
  }
  said.hasIndent = true;
  said.indentFromBook = true;
}

void StyleStack::SetLineHeight(const Opening& opening, ElementStyle& said) const noexcept {
  if (!opening.style.Has(CssProperty::kLineHeight)) {
    return;
  }
  const CssValue& value = opening.style[CssProperty::kLineHeight];
  if (value.kind == CssValue::Kind::kLength) {
    const std::int64_t number = value.number;
    said.lineHeight = {};
    if (value.unit == CssUnit::kNumber || value.unit == CssUnit::kEm) {
      said.lineHeight.kind = StyleLineHeight::Kind::kMultiple;
      said.lineHeight.multiple = AsSize(number);
    } else if (value.unit == CssUnit::kPercent) {
      said.lineHeight.kind = StyleLineHeight::Kind::kMultiple;
      said.lineHeight.multiple = AsSize(Over(number, 100));
    } else {
      said.lineHeight.kind = StyleLineHeight::Kind::kLength;
      said.lineHeight.length = AsLength(value, said.text.size, rootSize_);
    }
  } else if (value.keyword != CssKeyword::kInherit) {
    said.lineHeight = {};  // `normal` and `initial`.
  }
  said.lineHeightFromBook = true;
}

void StyleStack::SetMarker(const Opening& opening, ElementStyle& said) noexcept {
  const Asked& asked = opening.asked;
  const bool items = (opening.kind.flags & kItems) != 0;
  if (items) {
    said.marker = (opening.kind.flags & kNumbers) != 0 ? StyleMarker::kDecimal
                  : opening.lists == 1                 ? StyleMarker::kDisc
                  : opening.lists == 2                 ? StyleMarker::kCircle
                                                       : StyleMarker::kSquare;
    said.markerFromBook = false;
  }
  if ((items || said.display == StyleDisplay::kListItem) && asked.Has(kAskType)) {
    const std::string_view type = asked.values[kAskType];
    for (const MarkerWord& known : kNumberTypes) {
      if (type == known.word) {
        said.marker = known.marker;
        said.markerFromBook = true;
      }
    }
    for (const MarkerWord& known : kBulletTypes) {
      if (core::SameButForCase(type, known.word)) {
        said.marker = known.marker;
        said.markerFromBook = true;
      }
    }
  }
  if (opening.style.Has(CssProperty::kListStyleType)) {
    const CssKeyword keyword = opening.style[CssProperty::kListStyleType].keyword;
    said.marker =
        keyword == CssKeyword::kInherit ? static_cast<StyleMarker>(opening.outside.marker) : AsMarker(keyword);
    said.markerFromBook = true;
  }
}

void StyleStack::SetDirection(const Opening& opening, ElementStyle& said) noexcept {
  if (!opening.asked.Has(kAskDir)) {
    return;
  }
  const std::string_view direction = opening.asked.values[kAskDir];
  if (core::SameButForCase(direction, "rtl")) {
    said.rightToLeft = true;
  } else if (core::SameButForCase(direction, "ltr")) {
    said.rightToLeft = false;
  }
}

void StyleStack::SetWhiteSpace(const Opening& opening, ElementStyle& said) noexcept {
  if ((opening.kind.flags & kPre) != 0) {
    said.whiteSpace = StyleWhiteSpace::kAsWritten;
  }
  if (opening.style.Has(CssProperty::kWhiteSpace)) {
    const CssKeyword keyword = opening.style[CssProperty::kWhiteSpace].keyword;
    said.whiteSpace =
        keyword == CssKeyword::kInherit ? WhiteSpaceOf(opening.outside.flags) : WhiteSpaceDeclared(keyword);
    if (keyword == CssKeyword::kNowrap) {
      Count(StyleLeftOut::kNowrap);
    }
  }
}

void StyleStack::SetHiding(const Opening& opening, ElementStyle& said) noexcept {
  const CssStyle& style = opening.style;
  if (style.Has(CssProperty::kVisibility)) {
    const CssKeyword keyword = style[CssProperty::kVisibility].keyword;
    if (keyword != CssKeyword::kInherit) {
      said.invisible = keyword == CssKeyword::kHidden || keyword == CssKeyword::kCollapse;
    }
  }
  if (!CountInherit(style, CssProperty::kOpacity) && IsLength(style, CssProperty::kOpacity)) {
    said.transparent = said.transparent || style[CssProperty::kOpacity].number == 0;
  }
}

void StyleStack::SetQuotes(const Opening& opening, ElementStyle& said) noexcept {
  const CssStyle& style = opening.style;
  if (opening.kept) {
    const bool quoted = (opening.kind.flags & kQuoted) != 0;
    CountInherit(style, CssProperty::kBeforeContent);
    said.before = GeneratedOf(style, CssProperty::kBeforeContent, quoted ? StyleQuote::kOpen : StyleQuote::kNone);
    CountInherit(style, CssProperty::kAfterContent);
    said.after = GeneratedOf(style, CssProperty::kAfterContent, quoted ? StyleQuote::kClose : StyleQuote::kNone);
    if (!said.ShowsText()) {
      said.before = WithoutMark(said.before);
      said.after = WithoutMark(said.after);
    }
  }
  if (style.Has(CssProperty::kQuotes)) {
    const CssKeyword keyword = style[CssProperty::kQuotes].keyword;
    if (keyword != CssKeyword::kInherit) {
      said.noQuotes = keyword == CssKeyword::kNone;  // `auto` and `initial` show the marks.
    }
  }
}

void StyleStack::SetSpace(const Opening& opening, ElementStyle& said) noexcept {
  const Kind& kind = opening.kind;
  const CssStyle& style = opening.style;
  const bool page = (kind.flags & kPage) != 0;
  // In HTML, a list inside another list has no top or bottom margin.
  const bool nested = (kind.flags & kAnyList) != 0 && (opening.outside.flags & kInList) != 0;
  const std::int64_t marginEm = nested ? 0 : kind.marginEm;
  said.margin[kStyleTop] = Ems(marginEm, said.text.size);
  said.margin[kStyleBottom] = Ems(marginEm, said.text.size);
  said.margin[kStyleLeft] = Pixels(std::int64_t{kind.sidePx} + kind.leftPx);
  said.margin[kStyleRight] = Pixels(kind.sidePx);
  said.padding[kStyleLeft] = Pixels(kind.paddingLeft);
  for (std::size_t side = 0; side < 4; ++side) {
    for (const bool margin : {true, false}) {
      const CssProperty property = margin ? kMargins[side] : kPaddings[side];
      if (!style.Has(property) || CountInherit(style, property)) {
        continue;
      }
      // `auto` and `initial` count as zero.
      const CssValue& value = style[property];
      const StyleLength length =
          value.kind == CssValue::Kind::kLength ? AsLength(value, said.text.size, rootSize_) : StyleLength{};
      if (page) {
        if (!length.IsZero()) {
          Count(StyleLeftOut::kPageMargin);
        }
        continue;
      }
      const auto bit = static_cast<std::uint8_t>(1U << side);
      if (margin) {
        said.margin[side] = length;
        said.marginFromBook = static_cast<std::uint8_t>(said.marginFromBook | bit);
        const bool isAuto = Is(style, property, CssKeyword::kAuto);
        if (side == kStyleLeft) {
          said.marginLeftAuto = isAuto;
        } else if (side == kStyleRight) {
          said.marginRightAuto = isAuto;
        }
      } else {
        said.padding[side] = length;
        said.paddingFromBook = static_cast<std::uint8_t>(said.paddingFromBook | bit);
      }
    }
  }
}

void StyleStack::SetBorders(const Opening& opening, ElementStyle& said) noexcept {
  const CssStyle& style = opening.style;
  for (const std::size_t side : {kStyleTop, kStyleBottom}) {
    const bool top = side == kStyleTop;
    const CssProperty lineProperty = top ? CssProperty::kBorderTopStyle : CssProperty::kBorderBottomStyle;
    const CssProperty widthProperty = top ? CssProperty::kBorderTopWidth : CssProperty::kBorderBottomWidth;
    bool shows = (opening.kind.flags & kBordered) != 0;
    bool wide = true;
    bool book = false;
    if (style.Has(lineProperty) && !CountInherit(style, lineProperty)) {
      const CssKeyword keyword = style[lineProperty].keyword;
      shows = keyword != CssKeyword::kNone && keyword != CssKeyword::kHidden && keyword != CssKeyword::kInitial;
      book = true;
    }
    if (style.Has(widthProperty) && !CountInherit(style, widthProperty)) {
      const CssValue& value = style[widthProperty];
      // `initial` is `medium`, which is visible.
      wide = value.kind != CssValue::Kind::kLength || value.number > 0;
      book = true;
    }
    const auto bit = static_cast<std::uint8_t>(1U << side);
    said.borders = static_cast<std::uint8_t>(said.borders | (shows && wide ? bit : 0U));
    said.bordersFromBook = static_cast<std::uint8_t>(said.bordersFromBook | (book ? bit : 0U));
  }
  if (!said.ShowsPictures()) {
    said.bordersFromBook = static_cast<std::uint8_t>(said.bordersFromBook | said.borders);
    said.borders = 0;
  }
}

void StyleStack::SetBox(const Opening& opening, ElementStyle& said) noexcept {
  const CssStyle& style = opening.style;
  CountInherit(style, CssProperty::kWidth);
  if (IsLength(style, CssProperty::kWidth)) {
    said.hasWidth = true;
    said.width = AsLength(style[CssProperty::kWidth], said.text.size, rootSize_);
  }
  CountInherit(style, CssProperty::kHeight);
  if (IsLength(style, CssProperty::kHeight)) {
    said.hasHeight = true;
    said.height = AsLength(style[CssProperty::kHeight], said.text.size, rootSize_);
  }
  CountInherit(style, CssProperty::kFloat);
  if (Is(style, CssProperty::kFloat, CssKeyword::kLeft)) {
    said.floated = StyleFloat::kLeft;
  } else if (Is(style, CssProperty::kFloat, CssKeyword::kRight)) {
    said.floated = StyleFloat::kRight;
  }
}

void StyleStack::SetBreaks(const Opening& opening, ElementStyle& said) noexcept {
  const CssStyle& style = opening.style;
  said.keepWithNext = (opening.kind.flags & kKeepWithNext) != 0;
  CountInherit(style, CssProperty::kBreakBefore);
  said.breakBefore = Is(style, CssProperty::kBreakBefore, CssKeyword::kAlways);
  said.keepWithPrevious = Is(style, CssProperty::kBreakBefore, CssKeyword::kAvoid);
  if (style.Has(CssProperty::kBreakAfter) && !CountInherit(style, CssProperty::kBreakAfter)) {
    said.breakAfter = Is(style, CssProperty::kBreakAfter, CssKeyword::kAlways);
    said.keepWithNext = Is(style, CssProperty::kBreakAfter, CssKeyword::kAvoid);
    said.keepWithNextFromBook = true;
  }
  CountInherit(style, CssProperty::kBreakInside);
  said.keepTogether = Is(style, CssProperty::kBreakInside, CssKeyword::kAvoid);
}

void StyleStack::SetFirstLetter(const CssStyle& firstLetter, ElementStyle& said) const noexcept {
  if (firstLetter.set == 0) {
    return;
  }
  said.hasFirstLetter = true;
  said.firstLetter = said.text;
  SetText(firstLetter, said.text, true, rootSize_, said.firstLetter);
  said.firstLetterFloated = Is(firstLetter, CssProperty::kFloat, CssKeyword::kLeft) ||
                            Is(firstLetter, CssProperty::kFloat, CssKeyword::kRight);
}

StyleStack::Level StyleStack::LevelOf(const Opening& opening, const ElementStyle& said) noexcept {
  const TextStyle& text = said.text;
  const bool inList = (opening.kind.flags & kAnyList) != 0 || (opening.outside.flags & kInList) != 0;
  Level level;
  level.size = text.size;
  level.bits = LevelBits(said);
  level.fromBook = text.fromBook;
  level.letterSpacing = text.letterSpacing;
  level.lineMultiple = said.lineHeight.multiple;
  level.lineLength = said.lineHeight.length;
  level.indent = said.indent;
  level.familyLow = static_cast<std::uint16_t>(text.familyKey);
  level.familyHigh = static_cast<std::uint16_t>(text.familyKey >> 16U);
  level.family = std::to_underlying(text.family);
  level.language = text.language;
  level.align = std::to_underlying(said.align);
  level.marker = std::to_underlying(said.marker);
  level.lineKind = std::to_underlying(said.lineHeight.kind);
  level.lists = opening.lists;
  level.flags = static_cast<std::uint16_t>(
      (text.familyFromBook ? kFamilyFromBook : 0U) | (text.sizeFromBook ? kSizeFromBook : 0U) |
      (said.alignFromBook ? kAlignFromBook : 0U) | (said.hasIndent ? kHasIndent : 0U) |
      (said.indentFromBook ? kIndentFromBook : 0U) | (said.lineHeightFromBook ? kLineFromBook : 0U) |
      (said.markerFromBook ? kMarkerFromBook : 0U) | (said.rightToLeft ? kRightToLeft : 0U) |
      WhiteSpaceFlag(said.whiteSpace) | (inList ? kInList : 0U) | (said.noQuotes ? kNoQuotes : 0U) |
      (unsigned{std::to_underlying(said.after)} << kAfterShift));
  return level;
}

void StyleStack::Open(std::string_view name, const XmlAttributes& attributes, const CssStyle& style,
                      const CssStyle& firstLetter, ElementStyle& said) noexcept {
  said = {};
  work_ = 0;
  const Level outside = Outside();
  Opening opening{.kind = KindOf(name), .style = style, .outside = outside, .asked = {}, .kept = depth_ < levels_};
  if (!opening.kept) {
    Count(StyleLeftOut::kTooDeep);
  }

  said.display = DisplayOf(opening);
  const bool insideNothing = (outside.flags & kHidden) != 0 || hiddenFrom_ != kNotHidden;
  if (!insideNothing) {
    opening.asked = AskedOf(attributes);
    work_ += static_cast<std::uint32_t>(attributes.Count());
  }
  if (insideNothing || opening.asked.Has(kAskHidden) || OffPage(style)) {
    said.display = StyleDisplay::kNone;
  }
  if (said.display == StyleDisplay::kNone) {
    if (!insideNothing && (opening.kind.flags & kNotShown) != 0) {
      Count(StyleLeftOut::kNotShown);
    }
    OpenHidden(opening);
    return;
  }
  opening.inLine = said.display == StyleDisplay::kInline;
  const bool items = (opening.kind.flags & kItems) != 0;
  opening.lists = static_cast<std::uint8_t>(std::min<unsigned>(outside.lists + (items ? 1U : 0U), 255U));

  // Each part applies the default for the element's type, then the element's
  // attributes, and then the book's declarations. SetTextOf() comes first,
  // because the lengths in the other parts are relative to the font size.
  Inherit(outside, said);
  SetTextOf(opening, said.text);
  if (depth_ == 0) {
    rootSize_ = said.text.size;
  }
  SetAlign(opening, said);
  SetIndent(opening, said);
  SetLineHeight(opening, said);
  SetMarker(opening, said);
  SetDirection(opening, said);
  SetWhiteSpace(opening, said);
  SetHiding(opening, said);
  SetQuotes(opening, said);

  // The values that are not inherited.
  SetSpace(opening, said);
  SetBorders(opening, said);
  SetBox(opening, said);
  SetBreaks(opening, said);
  SetFirstLetter(firstLetter, said);

  if (opening.kept) {
    Store(depth_, LevelOf(opening, said));
  }
  ++depth_;
}

void StyleStack::Close() noexcept {
  if (depth_ != 0) {
    --depth_;
  }
  if (depth_ == hiddenFrom_) {
    hiddenFrom_ = kNotHidden;
  }
}

}  // namespace bn::epub
