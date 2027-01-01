#include "css_declarations.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <utility>

#include "core/text.h"
#include "css_sink.h"
#include "css_text.h"
#include "epub/css.h"

namespace bn::epub {

namespace {

using core::After;
using core::First;
using core::SameButForCase;
using css::Declare;
using css::NextPiece;
using css::Sink;
using css::Trimmed;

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
// The keywords of `font-variant-numeric` except normal. A value may not contain
// two keywords of the same kind.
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
// The values of `break-before` and `break-after`. A break to a left or a right
// page is an ordinary page break. CssReader drops breaks between columns.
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
// The markers of a list item. CSS has two names for each marker of Latin letters.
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
// The marker's position, which CssReader ignores in `list-style`.
constexpr std::array<std::string_view, 2> kListStylePositions = {"inside", "outside"};
// CssReader drops a value of `quotes` that lists the marks.
constexpr std::array<Word, 2> kQuotes = {{{"none", CssKeyword::kNone}, {"auto", CssKeyword::kAuto}}};
constexpr std::array<Word, 6> kWhiteSpaces = {{{"normal", CssKeyword::kNormal},
                                               {"nowrap", CssKeyword::kNowrap},
                                               {"pre", CssKeyword::kPre},
                                               {"pre-wrap", CssKeyword::kPreWrap},
                                               {"pre-line", CssKeyword::kPreLine},
                                               {"break-spaces", CssKeyword::kBreakSpaces}}};
constexpr std::array<Word, 5> kPositions = {{{"static", CssKeyword::kStatic},
                                             {"relative", CssKeyword::kRelative},
                                             {"absolute", CssKeyword::kAbsolute},
                                             {"fixed", CssKeyword::kFixed},
                                             {"sticky", CssKeyword::kSticky}}};
constexpr std::array<Word, 4> kTransforms = {{{"none", CssKeyword::kNone},
                                              {"capitalize", CssKeyword::kCapitalize},
                                              {"uppercase", CssKeyword::kUppercase},
                                              {"lowercase", CssKeyword::kLowercase}}};
constexpr std::array<Word, 3> kVisibilities = {
    {{"visible", CssKeyword::kVisible}, {"hidden", CssKeyword::kHidden}, {"collapse", CssKeyword::kCollapse}}};
// The only values of `content` that CssReader supports, besides an empty string
// (Declaring::Content()).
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
// The named border widths, in thousandths of a pixel, as CSS Backgrounds and
// Borders defines them.
struct WidthName {
  std::string_view name;
  std::int32_t thousandths;
};
constexpr std::array<WidthName, 3> kBorderWidths = {{{"thin", 1000}, {"medium", 3000}, {"thick", 5000}}};
// The color functions that CssReader recognizes.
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

// A unit that a sheet can use. It equals `times` / `over` of `unit`.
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
    {"pt", CssUnit::kPx, 4, 3},  // An inch is 96 pixels, or 72 points.
    {"pc", CssUnit::kPx, 16, 1},
    {"in", CssUnit::kPx, 96, 1},
    {"cm", CssUnit::kPx, 9600, 254},
    {"mm", CssUnit::kPx, 960, 254},
    {"q", CssUnit::kPx, 240, 254},
    {"ex", CssUnit::kEm, 1, 2},  // An approximation, because CssReader does not know the typeface.
    {"ch", CssUnit::kEm, 1, 2},
}};

// The lengths that a property accepts.
struct Lengths {
  bool negative = false;  // Negative lengths.
  bool number = false;    // Numbers without a unit, other than 0.
  bool percent = true;
};

// Parses a number with or without a unit, such as "1.5em", "-3px", "120%", or
// "0".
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
    return false;  // Scientific notation, which CssReader supports only in `opacity`.
  }
  std::int64_t number = (whole * 1000) + thousandths;
  CssUnit unit = CssUnit::kNumber;
  if (unitName.empty()) {
    if (number != 0 && !may.number) {
      return false;
    }
    // Zero needs no unit.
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
    // Rounds to the nearest thousandth.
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

// Parses a value of `opacity`, a number or a percentage. Sets `value` to 0 for a
// number of 0 or less, and to 1 for any other. Scientific notation is valid
// here, because a CSS minifier can write it. The function only looks for a digit
// other than zero, so it accepts numbers of any size.
bool ParseOpacity(std::string_view text, CssValue& value) noexcept {
  std::size_t at = text.starts_with('-') || text.starts_with('+') ? 1 : 0;
  // Moves `at` past a run of digits, and returns whether there was one.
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

// Parses the value of one declaration, and reports it to the sink. The functions
// return false for a value that CssReader drops.
class Declaring {
 public:
  Declaring(const Sink& sink, bool important) noexcept : sink_(sink), important_(important) {}

  // Parses one of a set of keywords.
  bool Words(CssProperty property, std::span<const Word> words, std::string_view text) const noexcept {
    CssValue value;
    if (!Everywhere(text, value) && !FindWord(words, text, value)) {
      return false;
    }
    sink_.Declare(property, value, important_);
    return true;
  }

  // Parses `content`. Reports an empty string as none, because both generate
  // nothing.
  bool Content(std::string_view text) const noexcept {
    if (text == "\"\"" || text == "''") {
      sink_.Declare(CssProperty::kContent, KeywordValue(CssKeyword::kNone), important_);
      return true;
    }
    return Words(CssProperty::kContent, kContents, text);
  }

  // Parses a length, or one of a set of keywords.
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
      // An integer from 1 to 1000.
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

  // Parses `text-decoration`, and keeps only the first kind of line that the
  // value names. Ignores the other words, such as a color or a line style.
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

  // Parses `margin` and `padding`: one to four values for the four sides.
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
        return false;  // `inherit` cannot be combined with other values.
      }
      if (!everywhere && !FindWord(words, piece, value) && !ParseLength(piece, may, value)) {
        return false;
      }
      ++count;
    }
    if (count == 0) {
      return false;
    }
    // The index of the value for the top, the right, the bottom, and the left.
    constexpr std::array<std::array<std::size_t, 4>, 4> kWhich = {
        {{0, 0, 0, 0}, {0, 1, 0, 1}, {0, 1, 2, 1}, {0, 1, 2, 3}}};
    for (std::size_t side = 0; side < 4; ++side) {
      const auto property = static_cast<CssProperty>(std::size_t{std::to_underlying(top)} + side);
      sink_.Declare(property, values[kWhich[count - 1][side]], important_);
    }
    return true;
  }

  // Parses `font-variant`, which in CSS also resets `font-variant-numeric`.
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

  // Parses `font-variant-numeric`: normal, or keywords of different kinds. Of
  // those, CssReader keeps only `oldstyle-nums`, and reports any other value as
  // normal.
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

  // Parses `font`: the style, the variant, and the weight in any order, then the
  // size, an optional `/` and line height, and the family. CSS resets every part
  // that the value leaves out to normal.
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
        // `normal` is the default for the style, the variant, and the weight.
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
    // CSS allows spaces on both sides of the slash. So the slash can end the
    // size's piece, begin the next piece, or be a piece by itself.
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

  // Parses `list-style`: the type, the position, and the image of the marker, in
  // any order. Keeps only the type. If the value names no type, CSS sets the type
  // to none if the value contains `none`, and to a disc otherwise.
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
          return false;  // A second type.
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

  // Parses a border's width: a length or a name, but not a percentage.
  bool BorderWidth(CssProperty property, std::string_view text) const noexcept {
    CssValue value;
    if (!Everywhere(text, value) && !WidthOf(text, value)) {
      return false;
    }
    sink_.Declare(property, value, important_);
    return true;
  }

  // Parses `border`, `border-top`, and `border-bottom`: a width, a line style,
  // and a color, in any order and each at most once. CSS resets a width that the
  // value leaves out to medium, and a style to none. CssReader ignores the
  // color.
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

  // Parses `border-style` and `border-width`: one to four values for the four
  // sides. Keeps only the values for the top and the bottom.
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
        return false;  // `inherit` cannot be combined with other values.
      }
      if (!everywhere && !(styles ? FindWord(kBorderStyles, piece, value) : WidthOf(piece, value))) {
        return false;
      }
      ++count;
    }
    if (count == 0) {
      return false;
    }
    // The bottom has the third of three or four values, and otherwise the first.
    sink_.Declare(top, values[0], important_);
    sink_.Declare(bottom, values[count >= 3 ? 2 : 0], important_);
    return true;
  }

 private:
  static bool Everywhere(std::string_view text, CssValue& value) noexcept { return FindWord(kEverywhere, text, value); }

  // Parses a border's width, as BorderWidth() does, without the keywords that
  // every property accepts.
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

  // Returns whether a piece of a value looks like a color: `#` and a valid
  // number of hex digits, a call of a color function, or any word of letters.
  // CssReader does not check the word against CSS's names of colors.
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

  // Returns whether a piece of a value is a complete `url(...)`.
  static bool IsUrl(std::string_view piece) noexcept {
    constexpr std::string_view kOpen = "url(";
    return piece.size() > kOpen.size() && SameButForCase(First(piece, kOpen.size()), kOpen) && piece.back() == ')';
  }

  const Sink& sink_;
  bool important_;
};

// Removes `!important` from the end of a value, and returns whether it was
// there.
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

// Returns the end of the comment that begins at `at`, or `at` if none begins
// there. An unclosed comment ends with the text.
std::size_t AfterComment(std::string_view text, std::size_t at) noexcept {
  if (!After(text, at).starts_with("/*")) {
    return at;
  }
  const std::size_t close = text.find("*/", at + 2);
  return close == std::string_view::npos ? text.size() : close + 2;
}

// Reports the declarations in `text`. A `;` separates two, except inside
// parentheses, quotes, or a comment. Removes comments where CssReader does in a
// sheet: everywhere except inside quotes and after a backslash. Joins the parts
// of a declaration that contains a comment in `joined`, and drops the
// declaration if it does not fit.
void DeclareAll(const Sink& sink, std::string_view text, std::span<char> joined) noexcept {
  std::size_t start = 0;
  std::uint32_t depth = 0;
  char quote = 0;
  std::size_t literal = std::string_view::npos;  // The byte after a backslash, which cannot open a comment.
  bool interrupted = false;
  std::size_t kept = 0;  // The bytes of the declaration in `joined`.
  bool tooLong = false;  // Whether the declaration did not fit in `joined`.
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

}  // namespace

std::string_view css::NextPiece(std::string_view& rest) noexcept {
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

void css::Declare(const Sink& sink, std::string_view text) noexcept {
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

void ReadCssDeclarations(std::string_view text, CssHandler& handler) noexcept {
  const Sink sink = {.handler = handler};
  if (!text.contains("/*")) {
    DeclareAll(sink, text, {});
    return;
  }
  std::array<char, CssReader::kMaxDeclaration> joined{};
  DeclareAll(sink, text, joined);
}

}  // namespace bn::epub
