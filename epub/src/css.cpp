#include "epub/css.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <utility>

#include "core/metrics.h"
#include "core/text.h"
#include "core/utf8.h"
#include "names.h"

namespace bn::epub {

namespace {

using core::After;
using core::First;

// The sheets read, and the rules in them reported to a handler.
core::Counter cssSheets{"css_sheets"};
core::Counter cssRules{"css_rules"};

// A byte that can be in a name: a letter, a digit, `-`, `_`, or part of a
// character beyond ASCII.
constexpr bool IsNameByte(char ch) noexcept {
  return core::IsAsciiLetter(ch) || core::IsAsciiDigit(ch) || ch == '-' || ch == '_' ||
         static_cast<unsigned char>(ch) >= 0x80U;
}

std::string_view ViewOf(std::span<const char> text) noexcept { return {text.data(), text.size()}; }

// `text` without the white space at either end, in a view or in place.
std::string_view Trimmed(std::string_view text) noexcept { return core::TrimAsciiSpace(text); }

std::span<char> Trimmed(std::span<char> text) noexcept {
  const std::string_view kept = core::TrimAsciiSpace(ViewOf(text));
  return text.subspan(static_cast<std::size_t>(kept.data() - text.data()), kept.size());
}

// The handler to report to, and the counts to update. ReadCssDeclarations()
// reads a `style` attribute with no counts to update.
struct Sink {
  CssHandler& handler;
  std::uint32_t* declarations = nullptr;
  std::array<std::uint32_t, kCssDroppedKinds>* dropped = nullptr;

  void Drop(CssDropped what, std::string_view text) const noexcept {
    if (dropped != nullptr) {
      ++(*dropped)[std::to_underlying(what)];
    }
    handler.OnDropped(what, text);
  }

  void Declare(CssProperty property, const CssValue& value, bool important) const noexcept {
    if (declarations != nullptr) {
      ++*declarations;
    }
    handler.OnDeclaration({.property = property, .value = value, .important = important});
  }
};

// ---- Values ----

struct Word {
  std::string_view name;
  CssKeyword keyword;
};

// The keywords that every property accepts.
constexpr std::array<Word, 3> kEverywhere = {
    {{"inherit", CssKeyword::kInherit}, {"unset", CssKeyword::kInherit}, {"initial", CssKeyword::kInitial}}};

constexpr std::array<Word, 3> kFontStyles = {
    {{"normal", CssKeyword::kNormal}, {"italic", CssKeyword::kItalic}, {"oblique", CssKeyword::kOblique}}};
constexpr std::array<Word, 4> kFontWeights = {{{"normal", CssKeyword::kNormal},
                                               {"bold", CssKeyword::kBold},
                                               {"bolder", CssKeyword::kBolder},
                                               {"lighter", CssKeyword::kLighter}}};
constexpr std::array<Word, 2> kFontVariants = {
    {{"normal", CssKeyword::kNormal}, {"small-caps", CssKeyword::kSmallCaps}}};
// The keywords that `font-variant-numeric` accepts besides normal, each
// with its kind: a value may not contain two keywords of the same kind.
struct NumericWord {
  std::string_view name;
  std::uint32_t kind;
};
constexpr std::array<NumericWord, 8> kNumericWords = {{{"lining-nums", 0},
                                                       {"oldstyle-nums", 0},
                                                       {"proportional-nums", 1},
                                                       {"tabular-nums", 1},
                                                       {"diagonal-fractions", 2},
                                                       {"stacked-fractions", 2},
                                                       {"ordinal", 3},
                                                       {"slashed-zero", 4}}};
constexpr std::array<Word, 9> kFontSizes = {{{"xx-small", CssKeyword::kXxSmall},
                                             {"x-small", CssKeyword::kXSmall},
                                             {"small", CssKeyword::kSmall},
                                             {"medium", CssKeyword::kMedium},
                                             {"large", CssKeyword::kLarge},
                                             {"x-large", CssKeyword::kXLarge},
                                             {"xx-large", CssKeyword::kXxLarge},
                                             {"smaller", CssKeyword::kSmaller},
                                             {"larger", CssKeyword::kLarger}}};
constexpr std::array<Word, 1> kNormalOnly = {{{"normal", CssKeyword::kNormal}}};
constexpr std::array<Word, 1> kAutoOnly = {{{"auto", CssKeyword::kAuto}}};
constexpr std::array<Word, 6> kTextAligns = {{{"left", CssKeyword::kLeft},
                                              {"right", CssKeyword::kRight},
                                              {"center", CssKeyword::kCenter},
                                              {"justify", CssKeyword::kJustify},
                                              {"start", CssKeyword::kStart},
                                              {"end", CssKeyword::kEnd}}};
constexpr std::array<Word, 4> kDecorations = {{{"none", CssKeyword::kNone},
                                               {"underline", CssKeyword::kUnderline},
                                               {"line-through", CssKeyword::kLineThrough},
                                               {"overline", CssKeyword::kOverline}}};
constexpr std::array<Word, 8> kVerticalAligns = {{{"baseline", CssKeyword::kBaseline},
                                                  {"sub", CssKeyword::kSub},
                                                  {"super", CssKeyword::kSuper},
                                                  {"top", CssKeyword::kTop},
                                                  {"bottom", CssKeyword::kBottom},
                                                  {"middle", CssKeyword::kMiddle},
                                                  {"text-top", CssKeyword::kTextTop},
                                                  {"text-bottom", CssKeyword::kTextBottom}}};
constexpr std::array<Word, 5> kDisplays = {{{"block", CssKeyword::kBlock},
                                            {"inline", CssKeyword::kInline},
                                            {"inline-block", CssKeyword::kInlineBlock},
                                            {"list-item", CssKeyword::kListItem},
                                            {"none", CssKeyword::kNone}}};
constexpr std::array<Word, 3> kFloats = {
    {{"left", CssKeyword::kLeft}, {"right", CssKeyword::kRight}, {"none", CssKeyword::kNone}}};
// Where a value can force a page break or avoid one. A break to a left or
// a right page counts as a break. CssReader skips breaks between columns.
constexpr std::array<Word, 9> kBreaksAround = {{{"auto", CssKeyword::kAuto},
                                                {"always", CssKeyword::kAlways},
                                                {"avoid", CssKeyword::kAvoid},
                                                {"page", CssKeyword::kAlways},
                                                {"left", CssKeyword::kAlways},
                                                {"right", CssKeyword::kAlways},
                                                {"recto", CssKeyword::kAlways},
                                                {"verso", CssKeyword::kAlways},
                                                {"avoid-page", CssKeyword::kAvoid}}};
constexpr std::array<Word, 3> kBreaksInside = {
    {{"auto", CssKeyword::kAuto}, {"avoid", CssKeyword::kAvoid}, {"avoid-page", CssKeyword::kAvoid}}};
// The marker before a list item. The Latin alphabet has two names.
constexpr std::array<Word, 12> kListStyleTypes = {{{"none", CssKeyword::kNone},
                                                   {"disc", CssKeyword::kDisc},
                                                   {"circle", CssKeyword::kCircle},
                                                   {"square", CssKeyword::kSquare},
                                                   {"decimal", CssKeyword::kDecimal},
                                                   {"decimal-leading-zero", CssKeyword::kDecimalLeadingZero},
                                                   {"lower-alpha", CssKeyword::kLowerAlpha},
                                                   {"lower-latin", CssKeyword::kLowerAlpha},
                                                   {"upper-alpha", CssKeyword::kUpperAlpha},
                                                   {"upper-latin", CssKeyword::kUpperAlpha},
                                                   {"lower-roman", CssKeyword::kLowerRoman},
                                                   {"upper-roman", CssKeyword::kUpperRoman}}};
// The marker's position, which `list-style` may contain and CssReader skips.
constexpr std::array<std::string_view, 2> kListStylePositions = {"inside", "outside"};
// Which quotation marks quotes show. CssReader drops a list of marks.
constexpr std::array<Word, 2> kQuotes = {{{"none", CssKeyword::kNone}, {"auto", CssKeyword::kAuto}}};
// How white space is laid out.
constexpr std::array<Word, 6> kWhiteSpaces = {{{"normal", CssKeyword::kNormal},
                                               {"nowrap", CssKeyword::kNowrap},
                                               {"pre", CssKeyword::kPre},
                                               {"pre-wrap", CssKeyword::kPreWrap},
                                               {"pre-line", CssKeyword::kPreLine},
                                               {"break-spaces", CssKeyword::kBreakSpaces}}};
// How an element is placed.
constexpr std::array<Word, 5> kPositions = {{{"static", CssKeyword::kStatic},
                                             {"relative", CssKeyword::kRelative},
                                             {"absolute", CssKeyword::kAbsolute},
                                             {"fixed", CssKeyword::kFixed},
                                             {"sticky", CssKeyword::kSticky}}};
// How an element's letters are cased.
constexpr std::array<Word, 4> kTransforms = {{{"none", CssKeyword::kNone},
                                              {"capitalize", CssKeyword::kCapitalize},
                                              {"uppercase", CssKeyword::kUppercase},
                                              {"lowercase", CssKeyword::kLowercase}}};
// Whether an element's text and pictures are shown.
constexpr std::array<Word, 3> kVisibilities = {
    {{"visible", CssKeyword::kVisible}, {"hidden", CssKeyword::kHidden}, {"collapse", CssKeyword::kCollapse}}};
// What a `::before` or `::after` generates: CssReader keeps only the
// quotation marks, and reports an empty string as none.
constexpr std::array<Word, 6> kContents = {{{"none", CssKeyword::kNone},
                                            {"normal", CssKeyword::kNormal},
                                            {"open-quote", CssKeyword::kOpenQuote},
                                            {"close-quote", CssKeyword::kCloseQuote},
                                            {"no-open-quote", CssKeyword::kNoOpenQuote},
                                            {"no-close-quote", CssKeyword::kNoCloseQuote}}};
// The line styles of a border.
constexpr std::array<Word, 10> kBorderStyles = {{{"none", CssKeyword::kNone},
                                                 {"hidden", CssKeyword::kHidden},
                                                 {"solid", CssKeyword::kSolid},
                                                 {"dotted", CssKeyword::kDotted},
                                                 {"dashed", CssKeyword::kDashed},
                                                 {"double", CssKeyword::kDouble},
                                                 {"groove", CssKeyword::kGroove},
                                                 {"ridge", CssKeyword::kRidge},
                                                 {"inset", CssKeyword::kInset},
                                                 {"outset", CssKeyword::kOutset}}};
// The named border widths, in thousandths of a pixel: CSS Backgrounds and
// Borders defines them as 1, 3 and 5 pixels.
struct WidthName {
  std::string_view name;
  std::int32_t thousandths;
};
constexpr std::array<WidthName, 3> kBorderWidths = {{{"thin", 1000}, {"medium", 3000}, {"thick", 5000}}};
// The functions that a color may be written with.
constexpr std::array<std::string_view, 4> kColourFunctions = {"rgb(", "rgba(", "hsl(", "hsla("};

CssValue KeywordValue(CssKeyword keyword) noexcept {
  CssValue value;
  value.kind = CssValue::Kind::kKeyword;
  value.keyword = keyword;
  return value;
}

CssValue FamiliesValue(std::string_view families) noexcept {
  CssValue value;
  value.kind = CssValue::Kind::kFamilies;
  value.families = families;
  value.familyClass = CssClassOfFamilies(families);
  value.number = static_cast<std::int32_t>(CssFamilyKey(families));
  return value;
}

bool FindWord(std::span<const Word> words, std::string_view text, CssValue& value) noexcept {
  for (const Word& word : words) {
    if (SameButForCase(text, word.name)) {
      value = KeywordValue(word.keyword);
      return true;
    }
  }
  return false;
}

// A unit, and how it converts to one of the units that CssReader keeps:
// one of it is `times` over `over` of `unit`.
struct UnitName {
  std::string_view name;
  CssUnit unit;
  std::int32_t times;
  std::int32_t over;
};

constexpr std::array<UnitName, 12> kUnits = {{
    {"px", CssUnit::kPx, 1, 1},
    {"em", CssUnit::kEm, 1, 1},
    {"rem", CssUnit::kRem, 1, 1},
    {"%", CssUnit::kPercent, 1, 1},
    {"pt", CssUnit::kPx, 4, 3},  // 96 pixels to the inch, and 72 points.
    {"pc", CssUnit::kPx, 16, 1},
    {"in", CssUnit::kPx, 96, 1},
    {"cm", CssUnit::kPx, 9600, 254},
    {"mm", CssUnit::kPx, 960, 254},
    {"q", CssUnit::kPx, 240, 254},
    {"ex", CssUnit::kEm, 1, 2},  // Near enough, for a face that is not known.
    {"ch", CssUnit::kEm, 1, 2},
}};

// What a length is allowed to be.
struct Lengths {
  bool negative = false;  // Below zero.
  bool number = false;    // A number with no unit, other than 0.
  bool percent = true;
};

// A number with its unit, or a number alone: "1.5em", "-3px", "120%", "0".
bool ParseLength(std::string_view text, Lengths may, CssValue& value) noexcept {
  std::size_t at = 0;
  bool below = false;
  if (at < text.size() && (text[at] == '+' || text[at] == '-')) {
    below = text[at] == '-';
    ++at;
  }
  std::int64_t whole = 0;
  std::int64_t thousandths = 0;
  bool digits = false;
  for (; at < text.size() && core::IsAsciiDigit(text[at]); ++at) {
    whole = std::min<std::int64_t>((whole * 10) + (text[at] - '0'), kCssMaxNumber);
    digits = true;
  }
  if (at < text.size() && text[at] == '.') {
    ++at;
    std::int64_t scale = 100;
    bool fraction = false;
    for (; at < text.size() && core::IsAsciiDigit(text[at]); ++at) {
      thousandths += scale * (text[at] - '0');
      scale /= 10;
      fraction = true;
    }
    if (!fraction) {
      return false;  // "1." is not a number.
    }
    digits = true;
  }
  if (!digits) {
    return false;
  }
  const std::string_view unitName = After(text, at);
  if (unitName.size() > 1 && (unitName[0] == 'e' || unitName[0] == 'E') &&
      (core::IsAsciiDigit(unitName[1]) || unitName[1] == '+' || unitName[1] == '-')) {
    return false;  // A number in scientific notation: no book has one.
  }
  std::int64_t number = (whole * 1000) + thousandths;
  CssUnit unit = CssUnit::kNumber;
  if (unitName.empty()) {
    if (number != 0 && !may.number) {
      return false;
    }
    // Zero in any unit is zero in every unit.
    unit = may.number ? CssUnit::kNumber : CssUnit::kPx;
  } else {
    const UnitName* found = nullptr;
    for (const UnitName& known : kUnits) {
      if (SameButForCase(unitName, known.name)) {
        found = &known;
      }
    }
    if (found == nullptr || (found->unit == CssUnit::kPercent && !may.percent)) {
      return false;
    }
    unit = found->unit;
    // To the nearest thousandth.
    number = ((std::min<std::int64_t>(number, kCssMaxNumber) * found->times) + (found->over / 2)) / found->over;
  }
  number = std::min<std::int64_t>(number, kCssMaxNumber);
  if (below) {
    if (!may.negative && number != 0) {
      return false;
    }
    number = -number;
  }
  value = CssValue();
  value.kind = CssValue::Kind::kLength;
  value.number = static_cast<std::int32_t>(number);
  value.unit = unit;
  return true;
}

// Reads a value of `opacity`, a number or a percentage, and sets `value` to 0
// if it is 0 or less, and to 1 if it is more. It reads a number in scientific
// notation too, because a tool that makes a sheet smaller can write one. It
// looks for a digit that is not zero and computes nothing, so that no number is
// too small or too large for it.
bool ParseOpacity(std::string_view text, CssValue& value) noexcept {
  std::size_t at = text.starts_with('-') || text.starts_with('+') ? 1 : 0;
  // Moves `at` past a run of digits, and returns whether there were any.
  bool zero = true;
  const auto digits = [text, &at, &zero](bool exponent) {
    const std::size_t from = at;
    for (; at < text.size() && core::IsAsciiDigit(text[at]); ++at) {
      zero = zero && (exponent || text[at] == '0');
    }
    return at != from;
  };
  bool number = digits(false);
  if (at < text.size() && text[at] == '.') {
    ++at;
    number = digits(false);  // "1." is not a number.
  }
  if (number && at < text.size() && (text[at] == 'e' || text[at] == 'E')) {
    ++at;
    at += at < text.size() && (text[at] == '-' || text[at] == '+') ? 1 : 0;
    number = digits(true);
  }
  at += at < text.size() && text[at] == '%' ? 1 : 0;
  if (!number || at != text.size()) {
    return false;
  }
  value = CssValue();
  value.kind = CssValue::Kind::kLength;
  value.unit = CssUnit::kNumber;
  value.number = zero || text.front() == '-' ? 0 : 1000;
  return true;
}

// Returns the next piece of a value, where spaces separate the pieces:
// the spaces inside parentheses and quotes stay in their piece. Moves
// `rest` past the piece.
std::string_view NextPiece(std::string_view& rest) noexcept {
  rest = Trimmed(rest);
  std::size_t at = 0;
  std::uint32_t depth = 0;
  char quote = 0;
  for (; at < rest.size(); ++at) {
    const char ch = rest[at];
    if (quote != 0) {
      if (ch == '\\' && at + 1 < rest.size()) {
        ++at;
      } else if (ch == quote) {
        quote = 0;
      }
    } else if (ch == '"' || ch == '\'') {
      quote = ch;
    } else if (ch == '(') {
      ++depth;
    } else if (ch == ')') {
      depth -= depth > 0 ? 1 : 0;
    } else if (depth == 0 && core::IsAsciiSpace(ch)) {
      break;
    }
  }
  const std::string_view piece = First(rest, at);
  rest = After(rest, at);
  return piece;
}

// Parses one declaration's value for a property and reports it to the sink.
class Declaring {
 public:
  Declaring(const Sink& sink, bool important) noexcept : sink_(sink), important_(important) {}

  // A property whose value is one of a set of keywords.
  bool Words(CssProperty property, std::span<const Word> words, std::string_view text) const noexcept {
    CssValue value;
    if (!Everywhere(text, value) && !FindWord(words, text, value)) {
      return false;
    }
    sink_.Declare(property, value, important_);
    return true;
  }

  // `content`: one of its keywords, or an empty string, which generates no
  // more than none does.
  bool Content(std::string_view text) const noexcept {
    if (text == "\"\"" || text == "''") {
      sink_.Declare(CssProperty::kContent, KeywordValue(CssKeyword::kNone), important_);
      return true;
    }
    return Words(CssProperty::kContent, kContents, text);
  }

  // A property whose value is a length, or one of a set of keywords.
  bool Length(CssProperty property, Lengths may, std::span<const Word> words, std::string_view text) const noexcept {
    CssValue value;
    if (!Everywhere(text, value) && !FindWord(words, text, value) && !ParseLength(text, may, value)) {
      return false;
    }
    sink_.Declare(property, value, important_);
    return true;
  }

  bool Opacity(std::string_view text) const noexcept {
    CssValue value;
    if (!Everywhere(text, value) && !ParseOpacity(text, value)) {
      return false;
    }
    sink_.Declare(CssProperty::kOpacity, value, important_);
    return true;
  }

  bool FontWeight(std::string_view text) const noexcept {
    CssValue value;
    if (!Everywhere(text, value) && !FindWord(kFontWeights, text, value)) {
      // A number from 1 to 1000, with nothing after the point.
      if (!ParseLength(text, {.number = true, .percent = false}, value) || value.unit != CssUnit::kNumber ||
          value.number < 1000 || value.number > 1'000'000 || value.number % 1000 != 0) {
        return false;
      }
    }
    sink_.Declare(CssProperty::kFontWeight, value, important_);
    return true;
  }

  bool FontFamily(std::string_view text) const noexcept {
    CssValue value;
    if (text.empty()) {
      return false;
    }
    if (!Everywhere(text, value)) {
      value = FamiliesValue(text);
    }
    sink_.Declare(CssProperty::kFontFamily, value, important_);
    return true;
  }

  // The lines drawn on text. Of several, the first one counts. The
  // function skips a color or a line style beside it.
  bool TextDecoration(std::string_view text) const noexcept {
    CssValue value;
    if (!Everywhere(text, value)) {
      bool found = false;
      for (std::string_view piece = NextPiece(text); !piece.empty() && !found; piece = NextPiece(text)) {
        found = FindWord(kDecorations, piece, value);
      }
      if (!found) {
        return false;
      }
    }
    sink_.Declare(CssProperty::kTextDecoration, value, important_);
    return true;
  }

  // `margin` and `padding`: one to four lengths, assigned to the four
  // sides as CSS specifies.
  bool Sides(CssProperty top, Lengths may, std::span<const Word> words, std::string_view text) const noexcept {
    std::array<CssValue, 4> values;
    std::size_t count = 0;
    for (std::string_view piece = NextPiece(text); !piece.empty(); piece = NextPiece(text)) {
      if (count == values.size()) {
        return false;
      }
      CssValue& value = values[count];
      const bool everywhere = Everywhere(piece, value);
      if (everywhere && (count != 0 || !Trimmed(text).empty())) {
        return false;  // `inherit` is the whole value or no part of it.
      }
      if (!everywhere && !FindWord(words, piece, value) && !ParseLength(piece, may, value)) {
        return false;
      }
      ++count;
    }
    if (count == 0) {
      return false;
    }
    // For top, right, bottom and left: which of the given values each takes.
    constexpr std::array<std::array<std::size_t, 4>, 4> kWhich = {
        {{0, 0, 0, 0}, {0, 1, 0, 1}, {0, 1, 2, 1}, {0, 1, 2, 3}}};
    for (std::size_t side = 0; side < 4; ++side) {
      const auto property = static_cast<CssProperty>(std::size_t{std::to_underlying(top)} + side);
      sink_.Declare(property, values[kWhich[count - 1][side]], important_);
    }
    return true;
  }

  // `font-variant`: its keywords. Also sets how figures are drawn to
  // normal, as any value of `font-variant` does in CSS.
  bool FontVariant(std::string_view text) const noexcept {
    CssValue value;
    if (Everywhere(text, value)) {
      sink_.Declare(CssProperty::kFontVariant, value, important_);
      sink_.Declare(CssProperty::kFontVariantNumeric, value, important_);
      return true;
    }
    if (!FindWord(kFontVariants, text, value)) {
      return false;
    }
    sink_.Declare(CssProperty::kFontVariant, value, important_);
    sink_.Declare(CssProperty::kFontVariantNumeric, KeywordValue(CssKeyword::kNormal), important_);
    return true;
  }

  // `font-variant-numeric`: normal, or one or more keywords for how
  // figures are drawn, no two of the same kind. Of those, the function
  // keeps only `oldstyle-nums`, and a value without it resolves to normal.
  bool FontVariantNumeric(std::string_view text) const noexcept {
    CssValue value = KeywordValue(CssKeyword::kNormal);
    if (!Everywhere(text, value) && !SameButForCase(Trimmed(text), "normal")) {
      std::uint32_t kinds = 0;
      std::string_view rest = text;
      for (std::string_view piece = NextPiece(rest); !piece.empty(); piece = NextPiece(rest)) {
        const NumericWord* found = nullptr;
        for (const NumericWord& word : kNumericWords) {
          if (SameButForCase(piece, word.name)) {
            found = &word;
          }
        }
        if (found == nullptr || (kinds & (1U << found->kind)) != 0) {
          return false;
        }
        kinds |= 1U << found->kind;
        if (found->name == "oldstyle-nums") {
          value = KeywordValue(CssKeyword::kOldstyleNums);
        }
      }
      if (kinds == 0) {
        return false;
      }
    }
    sink_.Declare(CssProperty::kFontVariantNumeric, value, important_);
    return true;
  }

  // `font`: style, variant and weight in any order, then the size, with
  // the line height after a `/` if the value has one, then the family.
  // It sets whatever the value leaves out to normal, as CSS specifies.
  bool Font(std::string_view text) const noexcept {
    CssValue all;
    if (Everywhere(text, all)) {
      for (const CssProperty property :
           {CssProperty::kFontStyle, CssProperty::kFontVariant, CssProperty::kFontVariantNumeric,
            CssProperty::kFontWeight, CssProperty::kFontSize, CssProperty::kLineHeight, CssProperty::kFontFamily}) {
        sink_.Declare(property, all, important_);
      }
      return true;
    }
    const CssValue normal = KeywordValue(CssKeyword::kNormal);
    CssValue style = normal;
    CssValue variant = normal;
    CssValue weight = normal;
    CssValue size;
    CssValue lineHeight = normal;
    std::string_view piece = NextPiece(text);
    for (int before = 0; before < 4 && !piece.empty(); ++before) {
      CssValue value;
      if (SameButForCase(piece, "normal")) {
        // Which of the three it is normal for makes no difference.
      } else if (FindWord(kFontStyles, piece, value)) {
        style = value;
      } else if (FindWord(kFontVariants, piece, value)) {
        variant = value;
      } else if (FindWord(kFontWeights, piece, value) ||
                 (ParseLength(piece, {.number = true, .percent = false}, value) && value.unit == CssUnit::kNumber &&
                  value.number >= 1000 && value.number <= 1'000'000 && value.number % 1000 == 0)) {
        weight = value;
      } else {
        break;
      }
      piece = NextPiece(text);
    }
    // The size, and the line height after a slash. CSS allows spaces on
    // either side of the slash, so the slash can end the size's piece, begin
    // the next piece, or be a piece by itself.
    std::size_t slash = piece.find('/');
    const std::string_view sizeText = First(piece, slash);
    if (!FindWord(kFontSizes, sizeText, size) && !ParseLength(sizeText, {}, size)) {
      return false;
    }
    if (slash == std::string_view::npos && Trimmed(text).starts_with('/')) {
      piece = NextPiece(text);
      slash = 0;
    }
    if (slash != std::string_view::npos) {
      std::string_view heightText = After(piece, slash + 1);
      if (heightText.empty()) {
        heightText = NextPiece(text);
      }
      if (!FindWord(kNormalOnly, heightText, lineHeight) && !ParseLength(heightText, {.number = true}, lineHeight)) {
        return false;
      }
    }
    const std::string_view family = Trimmed(text);
    if (family.empty()) {
      return false;
    }
    sink_.Declare(CssProperty::kFontStyle, style, important_);
    sink_.Declare(CssProperty::kFontVariant, variant, important_);
    sink_.Declare(CssProperty::kFontVariantNumeric, normal, important_);
    sink_.Declare(CssProperty::kFontWeight, weight, important_);
    sink_.Declare(CssProperty::kFontSize, size, important_);
    sink_.Declare(CssProperty::kLineHeight, lineHeight, important_);
    sink_.Declare(CssProperty::kFontFamily, FamiliesValue(family), important_);
    return true;
  }

  // `list-style`: the marker's type, its position and a picture for the
  // marker, in any order. The function keeps only the type. A `none`
  // applies to the picture if the value also has a type, and a type that
  // the value leaves out is a disc, as CSS specifies.
  bool ListStyle(std::string_view text) const noexcept {
    CssValue type;
    if (Everywhere(text, type)) {
      sink_.Declare(CssProperty::kListStyleType, type, important_);
      return true;
    }
    bool typed = false;
    bool none = false;
    std::size_t pieces = 0;
    for (std::string_view piece = NextPiece(text); !piece.empty(); piece = NextPiece(text)) {
      ++pieces;
      CssValue value;
      if (SameButForCase(piece, "none")) {
        none = true;
      } else if (FindWord(kListStyleTypes, piece, value)) {
        if (typed) {
          return false;  // Two marker types.
        }
        type = value;
        typed = true;
      } else if (std::ranges::none_of(kListStylePositions,
                                      [piece](std::string_view position) { return SameButForCase(piece, position); }) &&
                 !IsUrl(piece)) {
        return false;
      }
    }
    if (pieces == 0) {
      return false;
    }
    if (!typed) {
      type = KeywordValue(none ? CssKeyword::kNone : CssKeyword::kDisc);
    }
    sink_.Declare(CssProperty::kListStyleType, type, important_);
    return true;
  }

  // A border's width: a length, never a percentage, or one by name.
  bool BorderWidth(CssProperty property, std::string_view text) const noexcept {
    CssValue value;
    if (!Everywhere(text, value) && !WidthOf(text, value)) {
      return false;
    }
    sink_.Declare(property, value, important_);
    return true;
  }

  // `border`, `border-top` and `border-bottom`: a width, a line style and
  // a color, in any order and each at most once, for the sides that the
  // property names. Whatever the value leaves out takes CSS's initial
  // value: no line and a medium width. The function skips the color.
  bool Border(std::span<const CssProperty> styles, std::span<const CssProperty> widths,
              std::string_view text) const noexcept {
    CssValue style = KeywordValue(CssKeyword::kNone);
    CssValue width;
    WidthOf("medium", width);
    CssValue all;
    if (Everywhere(text, all)) {
      style = all;
      width = all;
    } else {
      bool styled = false;
      bool widened = false;
      bool coloured = false;
      std::size_t pieces = 0;
      for (std::string_view piece = NextPiece(text); !piece.empty(); piece = NextPiece(text)) {
        ++pieces;
        CssValue value;
        if (FindWord(kBorderStyles, piece, value)) {
          if (styled) {
            return false;
          }
          style = value;
          styled = true;
        } else if (WidthOf(piece, value)) {
          if (widened) {
            return false;
          }
          width = value;
          widened = true;
        } else if (!Everywhere(piece, value) && IsColour(piece) && !coloured) {
          coloured = true;
        } else {
          return false;
        }
      }
      if (pieces == 0) {
        return false;
      }
    }
    for (const CssProperty property : styles) {
      sink_.Declare(property, style, important_);
    }
    for (const CssProperty property : widths) {
      sink_.Declare(property, width, important_);
    }
    return true;
  }

  // `border-style` and `border-width`: one to four values, assigned to
  // the four sides as CSS specifies. It keeps the top's and the bottom's.
  bool BorderSides(CssProperty top, CssProperty bottom, bool styles, std::string_view text) const noexcept {
    std::array<CssValue, 4> values;
    std::size_t count = 0;
    for (std::string_view piece = NextPiece(text); !piece.empty(); piece = NextPiece(text)) {
      if (count == values.size()) {
        return false;
      }
      CssValue& value = values[count];
      const bool everywhere = Everywhere(piece, value);
      if (everywhere && (count != 0 || !Trimmed(text).empty())) {
        return false;  // `inherit` is the whole value or no part of it.
      }
      if (!everywhere && !(styles ? FindWord(kBorderStyles, piece, value) : WidthOf(piece, value))) {
        return false;
      }
      ++count;
    }
    if (count == 0) {
      return false;
    }
    // With one or two values, the bottom takes the top's value. With three
    // or four, the bottom takes its own, the third.
    sink_.Declare(top, values[0], important_);
    sink_.Declare(bottom, values[count >= 3 ? 2 : 0], important_);
    return true;
  }

 private:
  static bool Everywhere(std::string_view text, CssValue& value) noexcept { return FindWord(kEverywhere, text, value); }

  // A border's width by name or as a length, never a percentage.
  static bool WidthOf(std::string_view text, CssValue& value) noexcept {
    for (const WidthName& name : kBorderWidths) {
      if (SameButForCase(text, name.name)) {
        value = CssValue();
        value.kind = CssValue::Kind::kLength;
        value.number = name.thousandths;
        value.unit = CssUnit::kPx;
        return true;
      }
    }
    return ParseLength(text, {.percent = false}, value);
  }

  // Whether a piece of a value may be a color: `#` and three, four, six or
  // eight hex digits, a closed call of one of the color functions, or a
  // word made of letters, taken as a color's name (`transparent`,
  // `currentcolor` and the rest). It does not check which color it is.
  static bool IsColour(std::string_view piece) noexcept {
    if (!piece.empty() && piece.front() == '#') {
      const std::string_view digits = After(piece, 1);
      const bool hex = std::ranges::all_of(digits, core::IsAsciiHexDigit);
      return hex && (digits.size() == 3 || digits.size() == 4 || digits.size() == 6 || digits.size() == 8);
    }
    for (const std::string_view open : kColourFunctions) {
      if (piece.size() > open.size() && SameButForCase(First(piece, open.size()), open) && piece.back() == ')') {
        return true;
      }
    }
    return !piece.empty() && std::ranges::all_of(piece, core::IsAsciiLetter);
  }

  // Whether a piece of a value is `url(...)`, closed.
  static bool IsUrl(std::string_view piece) noexcept {
    constexpr std::string_view kOpen = "url(";
    return piece.size() > kOpen.size() && SameButForCase(First(piece, kOpen.size()), kOpen) && piece.back() == ')';
  }

  const Sink& sink_;
  bool important_;
};

// Removes `!important` from the end of a value, if it is there.
bool TakeImportant(std::string_view& value) noexcept {
  constexpr std::string_view kWord = "important";
  std::string_view text = Trimmed(value);
  if (text.size() < kWord.size() + 1 || !SameButForCase(After(text, text.size() - kWord.size()), kWord)) {
    return false;
  }
  text.remove_suffix(kWord.size());
  text = Trimmed(text);
  if (text.empty() || text.back() != '!') {
    return false;
  }
  text.remove_suffix(1);
  value = Trimmed(text);
  return true;
}

// Reports one declaration, "name: value", to the sink, or drops it.
void Declare(const Sink& sink, std::string_view text) noexcept {
  text = Trimmed(text);
  if (text.empty()) {
    return;
  }
  const std::size_t colon = text.find(':');
  const std::string_view name = Trimmed(First(text, colon));
  if (colon == std::string_view::npos || name.empty() || !std::ranges::all_of(name, IsNameByte)) {
    sink.Drop(CssDropped::kDeclaration, text);
    return;
  }
  std::string_view value = Trimmed(After(text, colon + 1));
  const Declaring declaring(sink, TakeImportant(value));
  const auto is = [name](std::string_view property) { return SameButForCase(name, property); };
  const Lengths anyLength = {.negative = true};
  const Lengths notBelowZero = {};
  bool known = true;
  bool understood = false;
  if (is("font-style")) {
    understood = declaring.Words(CssProperty::kFontStyle, kFontStyles, value);
  } else if (is("font-weight")) {
    understood = declaring.FontWeight(value);
  } else if (is("font-variant")) {
    understood = declaring.FontVariant(value);
  } else if (is("font-variant-numeric")) {
    understood = declaring.FontVariantNumeric(value);
  } else if (is("font-family")) {
    understood = declaring.FontFamily(value);
  } else if (is("font-size")) {
    understood = declaring.Length(CssProperty::kFontSize, notBelowZero, kFontSizes, value);
  } else if (is("font")) {
    understood = declaring.Font(value);
  } else if (is("line-height")) {
    understood = declaring.Length(CssProperty::kLineHeight, {.number = true}, kNormalOnly, value);
  } else if (is("text-align")) {
    understood = declaring.Words(CssProperty::kTextAlign, kTextAligns, value);
  } else if (is("text-indent")) {
    understood = declaring.Length(CssProperty::kTextIndent, anyLength, {}, value);
  } else if (is("text-decoration") || is("text-decoration-line")) {
    understood = declaring.TextDecoration(value);
  } else if (is("vertical-align")) {
    understood = declaring.Length(CssProperty::kVerticalAlign, anyLength, kVerticalAligns, value);
  } else if (is("margin")) {
    understood = declaring.Sides(CssProperty::kMarginTop, anyLength, kAutoOnly, value);
  } else if (is("margin-top")) {
    understood = declaring.Length(CssProperty::kMarginTop, anyLength, kAutoOnly, value);
  } else if (is("margin-right")) {
    understood = declaring.Length(CssProperty::kMarginRight, anyLength, kAutoOnly, value);
  } else if (is("margin-bottom")) {
    understood = declaring.Length(CssProperty::kMarginBottom, anyLength, kAutoOnly, value);
  } else if (is("margin-left")) {
    understood = declaring.Length(CssProperty::kMarginLeft, anyLength, kAutoOnly, value);
  } else if (is("padding")) {
    understood = declaring.Sides(CssProperty::kPaddingTop, notBelowZero, {}, value);
  } else if (is("padding-top")) {
    understood = declaring.Length(CssProperty::kPaddingTop, notBelowZero, {}, value);
  } else if (is("padding-right")) {
    understood = declaring.Length(CssProperty::kPaddingRight, notBelowZero, {}, value);
  } else if (is("padding-bottom")) {
    understood = declaring.Length(CssProperty::kPaddingBottom, notBelowZero, {}, value);
  } else if (is("padding-left")) {
    understood = declaring.Length(CssProperty::kPaddingLeft, notBelowZero, {}, value);
  } else if (is("display")) {
    understood = declaring.Words(CssProperty::kDisplay, kDisplays, value);
  } else if (is("float")) {
    understood = declaring.Words(CssProperty::kFloat, kFloats, value);
  } else if (is("page-break-before") || is("break-before")) {
    understood = declaring.Words(CssProperty::kBreakBefore, kBreaksAround, value);
  } else if (is("page-break-after") || is("break-after")) {
    understood = declaring.Words(CssProperty::kBreakAfter, kBreaksAround, value);
  } else if (is("page-break-inside") || is("break-inside")) {
    understood = declaring.Words(CssProperty::kBreakInside, kBreaksInside, value);
  } else if (is("width")) {
    understood = declaring.Length(CssProperty::kWidth, notBelowZero, kAutoOnly, value);
  } else if (is("height")) {
    understood = declaring.Length(CssProperty::kHeight, notBelowZero, kAutoOnly, value);
  } else if (is("list-style-type")) {
    understood = declaring.Words(CssProperty::kListStyleType, kListStyleTypes, value);
  } else if (is("list-style")) {
    understood = declaring.ListStyle(value);
  } else if (is("border")) {
    constexpr std::array<CssProperty, 2> kStyles = {CssProperty::kBorderTopStyle, CssProperty::kBorderBottomStyle};
    constexpr std::array<CssProperty, 2> kWidths = {CssProperty::kBorderTopWidth, CssProperty::kBorderBottomWidth};
    understood = declaring.Border(kStyles, kWidths, value);
  } else if (is("border-top")) {
    constexpr std::array<CssProperty, 1> kStyles = {CssProperty::kBorderTopStyle};
    constexpr std::array<CssProperty, 1> kWidths = {CssProperty::kBorderTopWidth};
    understood = declaring.Border(kStyles, kWidths, value);
  } else if (is("border-bottom")) {
    constexpr std::array<CssProperty, 1> kStyles = {CssProperty::kBorderBottomStyle};
    constexpr std::array<CssProperty, 1> kWidths = {CssProperty::kBorderBottomWidth};
    understood = declaring.Border(kStyles, kWidths, value);
  } else if (is("border-style")) {
    understood = declaring.BorderSides(CssProperty::kBorderTopStyle, CssProperty::kBorderBottomStyle, true, value);
  } else if (is("border-width")) {
    understood = declaring.BorderSides(CssProperty::kBorderTopWidth, CssProperty::kBorderBottomWidth, false, value);
  } else if (is("border-top-style")) {
    understood = declaring.Words(CssProperty::kBorderTopStyle, kBorderStyles, value);
  } else if (is("border-bottom-style")) {
    understood = declaring.Words(CssProperty::kBorderBottomStyle, kBorderStyles, value);
  } else if (is("border-top-width")) {
    understood = declaring.BorderWidth(CssProperty::kBorderTopWidth, value);
  } else if (is("border-bottom-width")) {
    understood = declaring.BorderWidth(CssProperty::kBorderBottomWidth, value);
  } else if (is("quotes")) {
    understood = declaring.Words(CssProperty::kQuotes, kQuotes, value);
  } else if (is("white-space")) {
    understood = declaring.Words(CssProperty::kWhiteSpace, kWhiteSpaces, value);
  } else if (is("position")) {
    understood = declaring.Words(CssProperty::kPosition, kPositions, value);
  } else if (is("top")) {
    understood = declaring.Length(CssProperty::kTop, anyLength, kAutoOnly, value);
  } else if (is("bottom")) {
    understood = declaring.Length(CssProperty::kBottom, anyLength, kAutoOnly, value);
  } else if (is("left")) {
    understood = declaring.Length(CssProperty::kLeft, anyLength, kAutoOnly, value);
  } else if (is("text-transform")) {
    understood = declaring.Words(CssProperty::kTextTransform, kTransforms, value);
  } else if (is("letter-spacing")) {
    understood =
        declaring.Length(CssProperty::kLetterSpacing, {.negative = true, .percent = false}, kNormalOnly, value);
  } else if (is("visibility")) {
    understood = declaring.Words(CssProperty::kVisibility, kVisibilities, value);
  } else if (is("opacity")) {
    understood = declaring.Opacity(value);
  } else if (is("content")) {
    understood = declaring.Content(value);
  } else {
    known = false;
  }
  if (!known) {
    sink.Drop(CssDropped::kProperty, name);
  } else if (!understood) {
    sink.Drop(CssDropped::kValue, text);
  }
}

// Where the comment that opens at `at` ends, or `at` if none opens there. A
// comment that nothing closes runs to the end of the text.
std::size_t AfterComment(std::string_view text, std::size_t at) noexcept {
  if (!After(text, at).starts_with("/*")) {
    return at;
  }
  const std::size_t close = text.find("*/", at + 2);
  return close == std::string_view::npos ? text.size() : close + 2;
}

// Declarations separated by `;`, where a `;` inside parentheses, quotes or a
// comment does not separate two. As CssReader does in a sheet, it removes a
// comment wherever it is except inside quotes or after a backslash. It puts
// a declaration that a comment interrupts together in `joined`, and leaves
// such a declaration out if it is longer than that.
void DeclareAll(const Sink& sink, std::string_view text, std::span<char> joined) noexcept {
  std::size_t start = 0;
  std::uint32_t depth = 0;
  char quote = 0;
  std::size_t literal = std::string_view::npos;  // The byte after a backslash, which opens no comment.
  bool interrupted = false;
  std::size_t kept = 0;  // How much of the declaration is in `joined`,
  bool tooLong = false;  // and whether there was more.
  const auto keep = [&](std::size_t end) {
    const std::string_view more = First(After(text, start), end - start);
    const std::size_t fits = std::min(more.size(), joined.size() - kept);
    std::copy_n(more.begin(), fits, joined.begin() + static_cast<std::ptrdiff_t>(kept));
    kept += fits;
    tooLong = tooLong || fits < more.size();
  };
  for (std::size_t at = 0; at <= text.size(); ++at) {
    const char ch = at < text.size() ? text[at] : ';';
    if (at < text.size() && quote != 0) {
      if (ch == '\\') {
        ++at;
      } else if (ch == quote) {
        quote = 0;
      }
    } else if (at < text.size() && at != literal && AfterComment(text, at) != at) {
      keep(at);
      interrupted = true;
      start = AfterComment(text, at);
      at = start - 1;
    } else if (at < text.size() && ch == '\\' && at != literal) {
      literal = at + 1;
    } else if (at < text.size() && (ch == '"' || ch == '\'')) {
      quote = ch;
    } else if (at < text.size() && ch == '(') {
      ++depth;
    } else if (at < text.size() && ch == ')') {
      depth -= depth > 0 ? 1 : 0;
    } else if (ch == ';' && (depth == 0 || at >= text.size())) {
      const std::size_t end = std::min(at, text.size());
      if (!interrupted) {
        Declare(sink, First(After(text, start), end - start));
      } else {
        keep(end);
        const std::string_view whole = Trimmed(std::string_view(joined.data(), kept));
        if (tooLong) {
          sink.Drop(CssDropped::kTooLong, whole);
        } else {
          Declare(sink, whole);
        }
      }
      start = at + 1;
      interrupted = false;
      kept = 0;
      tooLong = false;
    }
  }
}

// ---- Selectors ----

// Decodes an escape. `at` points just after the backslash, and the
// function moves it past the escape. The function writes the escaped
// character at `out`, and moves `out` past that character.
void TakeEscape(std::span<char> text, std::size_t& at, std::size_t& out) noexcept {
  if (!core::IsAsciiHexDigit(text[at])) {
    text[out++] = text[at++];
    return;
  }
  // Up to six hex digits of a code point, and one space after them.
  std::uint32_t code = 0;
  for (int digits = 0; digits < 6 && at < text.size() && core::IsAsciiHexDigit(text[at]); ++digits, ++at) {
    code = (code * 16) + static_cast<std::uint32_t>(core::AsciiHexValue(text[at]));
  }
  if (at < text.size() && core::IsAsciiSpace(text[at])) {
    ++at;
  }
  if (code == 0 || !core::IsScalarValue(code)) {
    // No character has that code point, so the replacement character
    // U+FFFD stands for it. U+FFFD takes three bytes, and "\0" is two. The
    // function writes the text in place, where it reads it from, and the
    // writing must not overtake the reading. So where the writing is fewer
    // than three bytes behind the reading, as after "\0", it writes `?`.
    code = at - out >= 3 ? core::kReplacementCharacter : '?';
  }
  // Writes the character as UTF-8. For a valid code point, the UTF-8 is
  // never longer than the backslash and the digits it was written with.
  std::array<char, core::kMostCharacterBytes> bytes{};
  const std::size_t count = core::EncodeCharacter(code, bytes);
  for (std::size_t i = 0; i < count; ++i) {
    text[out++] = bytes[i];
  }
}

// Reads the name at `at`, decoding its escapes in place, and moves `at`
// past it. Returns an empty name if there is no name there.
std::string_view TakeName(std::span<char> text, std::size_t& at) noexcept {
  const std::size_t start = at;
  std::size_t out = at;
  // A name begins with a letter, `_` or a byte beyond ASCII, after one `-`
  // or none, or with two `-`.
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

// Reads the string whose opening quote is at `at`, removing its quotes and
// decoding its escapes in place, and moves `at` past it. Returns false if
// the string is not closed before its line or the text ends.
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
      at += 2;  // A line's end after a backslash is not part of the string.
    } else {
      ++at;
      TakeEscape(text, at, out);
    }
  }
  return false;
}

void LowerInPlace(std::span<char> text) noexcept {
  for (char& ch : text) {
    ch = AsciiLower(ch);
  }
}

void SkipSpaces(std::span<const char> text, std::size_t& at) noexcept {
  while (at < text.size() && core::IsAsciiSpace(text[at])) {
    ++at;
  }
}

// Reads a selector's test of an attribute's value, from after the
// attribute's name up to the `]`, and moves `at` past the `]`. Returns
// false if the text there is not such a test.
bool TakeAttributeValue(std::span<char> text, std::size_t& at, CssAttribute& attribute) noexcept {
  SkipSpaces(text, at);
  if (at < text.size() && text[at] == ']') {
    ++at;
    return true;
  }

  // The test's operator, then the value: a string or a name.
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

  // After the value there may be an `i`, to ignore case, or an `s`, to
  // match the case as written, which is also the default.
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

// Reads an attribute test of a selector, with `at` at its `[`, and moves
// `at` past its `]`. Returns false if the text there is not one.
bool TakeAttribute(std::span<char> text, std::size_t& at, CssAttribute& attribute) noexcept {
  attribute = CssAttribute();
  ++at;
  SkipSpaces(text, at);

  // The name, which may have a namespace prefix and a `|` before it: `*|`
  // for any namespace, and `|` alone for no namespace, which is also what a
  // name without a prefix means.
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
    // That was a prefix, and the name comes after it.
    localStart = ++at;
    localLength = TakeName(text, at).size();
    if (localLength == 0) {
      return false;
    }
  }
  if (!TakeAttributeValue(text, at, attribute)) {
    return false;
  }

  // Now that the text is known to be an attribute test, the function
  // rewrites the name as a document writes it: in lowercase, and after a
  // prefix, a `:` and the rest. It writes the rest no further on than where
  // it read it.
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

// Moves `at` from the bracket that opens at it to just after the bracket
// that closes it, or to the end.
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

// Reads one selector and reports it to the sink, or reports why it dropped
// the selector. Returns false if it dropped the selector.
bool ReadSelector(const Sink& sink, std::span<char> text) noexcept {
  text = Trimmed(text);
  const std::string_view whole = ViewOf(text);
  std::array<CssCompound, CssReader::kMaxCompounds> compounds;
  std::array<std::string_view, CssReader::kMaxClasses> classes;
  std::array<CssAttribute, CssReader::kMaxAttributes> attributes;
  // Where each part's classes begin in `classes`, and how many it has. The
  // same for its attribute tests.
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
  bool wantPart = true;  // A part has to come next: the start, or after a `>` or a `+`.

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
      // Nothing may come after a pseudo-element, and there is room for only
      // kMaxCompounds parts.
      sink.Drop(CssDropped::kSelectorOther, whole);
      return false;
    }

    // One part: an element's name or `*`, then classes, an id, attribute
    // tests and pseudo-classes, in any order.
    CssCompound& compound = compounds[compoundCount];
    compound = CssCompound();
    compound.combinator = combinator;
    classStart[compoundCount] = classTotal;
    attributeStart[compoundCount] = attributeTotal;
    bool any = false;
    bool link = false;  // The part has `:link`, and its test of `href`.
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
      sink.Drop(CssDropped::kSelectorOther, whole);  // A name with a namespace prefix.
      return false;
    }
    while (at < text.size() && !core::IsAsciiSpace(text[at]) && text[at] != '>' && text[at] != '+' && text[at] != '~') {
      const char mark = text[at];
      if (pseudoElement != CssPseudoElement::kNone) {
        sink.Drop(CssDropped::kSelectorOther, whole);  // Nothing may come after a pseudo-element, even in its own part.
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
      // A pseudo-class, with one colon, or a pseudo-element, with two. The
      // four pseudo-elements that predate the double colon may have one.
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
        // A link is an element that has an `href`: the part tests for the
        // attribute, as if the sheet had written `[href]`, once however
        // often the part has `:link`. Without an element name, the test also
        // matches an SVG `image` that names its picture with a plain `href`
        // (docs/css.md).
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

// Where the next selector of a list ends: at a comma that is not inside
// brackets or quotes, or at the end.
std::size_t SelectorEnd(std::span<const char> text) noexcept {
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

// Returns the URL in `url(x)`, `url("x")` or `"x"`, and sets `after` to
// what follows it. Returns an empty URL if `text` is none of those.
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

// The text of a prelude without the `<!--` and `-->` that may surround a
// sheet inside an HTML page, or the byte order mark that some files begin
// with: none of them is part of the first selector.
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

// The size that the header states.
static_assert(sizeof(CssReader) < 2048);

const char* CssPropertyName(CssProperty property) noexcept {
  switch (property) {
    case CssProperty::kFontStyle:
      return "font-style";
    case CssProperty::kFontWeight:
      return "font-weight";
    case CssProperty::kFontVariant:
      return "font-variant";
    case CssProperty::kFontFamily:
      return "font-family";
    case CssProperty::kFontSize:
      return "font-size";
    case CssProperty::kLineHeight:
      return "line-height";
    case CssProperty::kTextAlign:
      return "text-align";
    case CssProperty::kTextIndent:
      return "text-indent";
    case CssProperty::kTextDecoration:
      return "text-decoration";
    case CssProperty::kVerticalAlign:
      return "vertical-align";
    case CssProperty::kMarginTop:
      return "margin-top";
    case CssProperty::kMarginRight:
      return "margin-right";
    case CssProperty::kMarginBottom:
      return "margin-bottom";
    case CssProperty::kMarginLeft:
      return "margin-left";
    case CssProperty::kPaddingTop:
      return "padding-top";
    case CssProperty::kPaddingRight:
      return "padding-right";
    case CssProperty::kPaddingBottom:
      return "padding-bottom";
    case CssProperty::kPaddingLeft:
      return "padding-left";
    case CssProperty::kDisplay:
      return "display";
    case CssProperty::kFloat:
      return "float";
    case CssProperty::kBreakBefore:
      return "break-before";
    case CssProperty::kBreakAfter:
      return "break-after";
    case CssProperty::kBreakInside:
      return "break-inside";
    case CssProperty::kWidth:
      return "width";
    case CssProperty::kHeight:
      return "height";
    case CssProperty::kListStyleType:
      return "list-style-type";
    case CssProperty::kBorderTopStyle:
      return "border-top-style";
    case CssProperty::kBorderBottomStyle:
      return "border-bottom-style";
    case CssProperty::kBorderTopWidth:
      return "border-top-width";
    case CssProperty::kBorderBottomWidth:
      return "border-bottom-width";
    case CssProperty::kFontVariantNumeric:
      return "font-variant-numeric";
    case CssProperty::kQuotes:
      return "quotes";
    case CssProperty::kWhiteSpace:
      return "white-space";
    case CssProperty::kPosition:
      return "position";
    case CssProperty::kTop:
      return "top";
    case CssProperty::kBottom:
      return "bottom";
    case CssProperty::kLeft:
      return "left";
    case CssProperty::kTextTransform:
      return "text-transform";
    case CssProperty::kLetterSpacing:
      return "letter-spacing";
    case CssProperty::kVisibility:
      return "visibility";
    case CssProperty::kOpacity:
      return "opacity";
    case CssProperty::kContent:
      return "content";
    case CssProperty::kBeforeContent:
      return "::before content";
    case CssProperty::kAfterContent:
      return "::after content";
  }
  return "unknown";
}

const char* CssKeywordName(CssKeyword keyword) noexcept {
  switch (keyword) {
    case CssKeyword::kNone:
      return "none";
    case CssKeyword::kInherit:
      return "inherit";
    case CssKeyword::kInitial:
      return "initial";
    case CssKeyword::kNormal:
      return "normal";
    case CssKeyword::kAuto:
      return "auto";
    case CssKeyword::kItalic:
      return "italic";
    case CssKeyword::kOblique:
      return "oblique";
    case CssKeyword::kBold:
      return "bold";
    case CssKeyword::kBolder:
      return "bolder";
    case CssKeyword::kLighter:
      return "lighter";
    case CssKeyword::kSmallCaps:
      return "small-caps";
    case CssKeyword::kLeft:
      return "left";
    case CssKeyword::kRight:
      return "right";
    case CssKeyword::kCenter:
      return "center";
    case CssKeyword::kJustify:
      return "justify";
    case CssKeyword::kStart:
      return "start";
    case CssKeyword::kEnd:
      return "end";
    case CssKeyword::kUnderline:
      return "underline";
    case CssKeyword::kLineThrough:
      return "line-through";
    case CssKeyword::kOverline:
      return "overline";
    case CssKeyword::kBaseline:
      return "baseline";
    case CssKeyword::kSub:
      return "sub";
    case CssKeyword::kSuper:
      return "super";
    case CssKeyword::kTop:
      return "top";
    case CssKeyword::kBottom:
      return "bottom";
    case CssKeyword::kMiddle:
      return "middle";
    case CssKeyword::kTextTop:
      return "text-top";
    case CssKeyword::kTextBottom:
      return "text-bottom";
    case CssKeyword::kBlock:
      return "block";
    case CssKeyword::kInline:
      return "inline";
    case CssKeyword::kInlineBlock:
      return "inline-block";
    case CssKeyword::kListItem:
      return "list-item";
    case CssKeyword::kAlways:
      return "always";
    case CssKeyword::kAvoid:
      return "avoid";
    case CssKeyword::kXxSmall:
      return "xx-small";
    case CssKeyword::kXSmall:
      return "x-small";
    case CssKeyword::kSmall:
      return "small";
    case CssKeyword::kMedium:
      return "medium";
    case CssKeyword::kLarge:
      return "large";
    case CssKeyword::kXLarge:
      return "x-large";
    case CssKeyword::kXxLarge:
      return "xx-large";
    case CssKeyword::kSmaller:
      return "smaller";
    case CssKeyword::kLarger:
      return "larger";
    case CssKeyword::kDisc:
      return "disc";
    case CssKeyword::kCircle:
      return "circle";
    case CssKeyword::kSquare:
      return "square";
    case CssKeyword::kDecimal:
      return "decimal";
    case CssKeyword::kDecimalLeadingZero:
      return "decimal-leading-zero";
    case CssKeyword::kLowerAlpha:
      return "lower-alpha";
    case CssKeyword::kUpperAlpha:
      return "upper-alpha";
    case CssKeyword::kLowerRoman:
      return "lower-roman";
    case CssKeyword::kUpperRoman:
      return "upper-roman";
    case CssKeyword::kHidden:
      return "hidden";
    case CssKeyword::kSolid:
      return "solid";
    case CssKeyword::kDotted:
      return "dotted";
    case CssKeyword::kDashed:
      return "dashed";
    case CssKeyword::kDouble:
      return "double";
    case CssKeyword::kGroove:
      return "groove";
    case CssKeyword::kRidge:
      return "ridge";
    case CssKeyword::kInset:
      return "inset";
    case CssKeyword::kOutset:
      return "outset";
    case CssKeyword::kOldstyleNums:
      return "oldstyle-nums";
    case CssKeyword::kOpenQuote:
      return "open-quote";
    case CssKeyword::kCloseQuote:
      return "close-quote";
    case CssKeyword::kNoOpenQuote:
      return "no-open-quote";
    case CssKeyword::kNoCloseQuote:
      return "no-close-quote";
    case CssKeyword::kNowrap:
      return "nowrap";
    case CssKeyword::kPre:
      return "pre";
    case CssKeyword::kPreWrap:
      return "pre-wrap";
    case CssKeyword::kPreLine:
      return "pre-line";
    case CssKeyword::kBreakSpaces:
      return "break-spaces";
    case CssKeyword::kStatic:
      return "static";
    case CssKeyword::kRelative:
      return "relative";
    case CssKeyword::kAbsolute:
      return "absolute";
    case CssKeyword::kFixed:
      return "fixed";
    case CssKeyword::kSticky:
      return "sticky";
    case CssKeyword::kCapitalize:
      return "capitalize";
    case CssKeyword::kUppercase:
      return "uppercase";
    case CssKeyword::kLowercase:
      return "lowercase";
    case CssKeyword::kVisible:
      return "visible";
    case CssKeyword::kCollapse:
      return "collapse";
  }
  return "unknown";
}

const char* CssPseudoElementName(CssPseudoElement pseudoElement) noexcept {
  switch (pseudoElement) {
    case CssPseudoElement::kNone:
      return "";
    case CssPseudoElement::kFirstLetter:
      return "::first-letter";
    case CssPseudoElement::kBefore:
      return "::before";
    case CssPseudoElement::kAfter:
      return "::after";
  }
  return "?";
}

const char* CssUnitName(CssUnit unit) noexcept {
  switch (unit) {
    case CssUnit::kNumber:
      return "";
    case CssUnit::kPx:
      return "px";
    case CssUnit::kEm:
      return "em";
    case CssUnit::kRem:
      return "rem";
    case CssUnit::kPercent:
      return "%";
  }
  return "?";
}

const char* CssAttributeTestName(CssAttributeTest test) noexcept {
  switch (test) {
    case CssAttributeTest::kPresent:
      return "";
    case CssAttributeTest::kEquals:
      return "=";
    case CssAttributeTest::kWord:
      return "~=";
    case CssAttributeTest::kDash:
      return "|=";
    case CssAttributeTest::kBegins:
      return "^=";
    case CssAttributeTest::kEnds:
      return "$=";
    case CssAttributeTest::kContains:
      return "*=";
  }
  return "?";
}

const char* CssDroppedName(CssDropped dropped) noexcept {
  switch (dropped) {
    case CssDropped::kSelectorAttribute:
      return "attribute selector";
    case CssDropped::kSelectorPseudoClass:
      return "pseudo-class";
    case CssDropped::kSelectorPseudoElement:
      return "pseudo-element";
    case CssDropped::kSelectorCombinator:
      return "sibling selector";
    case CssDropped::kSelectorOther:
      return "selector";
    case CssDropped::kRule:
      return "rule";
    case CssDropped::kProperty:
      return "property";
    case CssDropped::kValue:
      return "value";
    case CssDropped::kDeclaration:
      return "declaration";
    case CssDropped::kAtRule:
      return "at-rule";
    case CssDropped::kMedia:
      return "media block";
    case CssDropped::kTooLong:
      return "too long";
  }
  return "unknown";
}

const char* CssStatusName(CssStatus status) noexcept {
  switch (status) {
    case CssStatus::kOk:
      return "ok";
    case CssStatus::kNotStarted:
      return "not started";
    case CssStatus::kSourceFailed:
      return "source failed";
  }
  return "unknown";
}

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
    // A query with a condition in parentheses never applies, whatever the
    // rest contains: see the top of the header.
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
      continue;  // A query that this function does not understand.
    }
    const bool screen = SameButForCase(word, "all") || SameButForCase(word, "screen");
    if (screen != turned) {
      return true;
    }
  }
  return false;
}

std::uint32_t CssFamilyKey(std::string_view families) noexcept {
  std::array<char, 128> buffer{};
  const auto name = CssNextFamily(families, buffer);
  if (name.empty() || name.size() == buffer.size() || name == "serif" || name == "sans-serif" || name == "monospace" ||
      name == "cursive" || name == "fantasy" || name == "system-ui") {
    return 0;
  }
  std::uint32_t key = 2166136261U;
  for (const char ch : name) {
    key = (key ^ static_cast<std::uint8_t>(ch)) * 16777619U;
  }
  return key & 0x7fffffffU;
}

std::string_view CssNextFamily(std::string_view& rest, std::span<char> name) noexcept {
  std::size_t length = 0;
  const auto add = [&name, &length](char ch) {
    if (length < name.size()) {
      name[length++] = AsciiLower(ch);
    }
  };
  while (!rest.empty() && length == 0) {
    // One name: up to a comma that is not inside quotes.
    char quote = 0;
    bool space = false;
    std::size_t at = 0;
    for (; at < rest.size(); ++at) {
      const char ch = rest[at];
      if (quote != 0) {
        if (ch == quote) {
          quote = 0;
          continue;
        }
        if (ch == '\\' && at + 1 < rest.size()) {
          ++at;
        }
      } else if (ch == '"' || ch == '\'') {
        quote = ch;
        continue;
      } else if (ch == ',') {
        break;
      }
      if (core::IsAsciiSpace(rest[at])) {
        space = length != 0;
        continue;
      }
      if (space) {
        add(' ');
        space = false;
      }
      add(rest[at]);
    }
    rest = After(rest, at + 1);
  }
  return {name.data(), length};
}

void ReadCssDeclarations(std::string_view text, CssHandler& handler) noexcept {
  const Sink sink = {.handler = handler};
  if (!text.contains("/*")) {
    DeclareAll(sink, text, {});
    return;
  }
  std::array<char, CssReader::kMaxDeclaration> joined{};
  DeclareAll(sink, text, joined);
}

// ---- A sheet ----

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

// Take() removes comments wherever they are, except inside quotes, so that
// nothing after it sees one.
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
      slash_ = true;  // Held back until the next byte shows whether it opens a comment.
      return;
    }
  }
  TakeText(ch);
}

void CssReader::TakeText(char ch) noexcept {
  // Inside quotes, and after a backslash, a byte has no special meaning.
  if (quote_ != 0 || escaped_) {
    if (place_ != Place::kSkippedBlock) {
      Keep(ch);
    }
    if (escaped_) {
      escaped_ = false;
    } else if (ch == '\\') {
      escaped_ = true;
    } else if (ch == quote_ || ch == '\n') {
      quote_ = 0;  // A string ends at its closing quote, or at a line's end if it was left open.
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
    // A block begins here whatever brackets are open before it, so that a
    // bracket that was never closed does not consume the rest of the sheet.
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
      // The end of an `@media` block that CssReader was reading, or a stray
      // `}`, which CssReader skips with whatever came before it.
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
      ++mediaDepth_;  // CssReader reads its rules like any others, and its `}` closes it.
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
  // The handler learns that a rule has begun when CssReader finds the
  // rule's first readable selector, and not before.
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
      // A sheet that ends inside a rule ends the rule.
      EndDeclaration();
      EndRule();
      break;
    case Place::kPrelude:
      // An at-rule followed only by the end of the sheet is complete.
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
