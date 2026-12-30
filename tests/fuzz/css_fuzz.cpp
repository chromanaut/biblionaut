// The fuzz target for the CSS reader (epub/css.h).
//
// The input:
//
//   byte 0   bits 0 to 2: how many bytes the source returns from a call
//   the rest a style sheet, or bytes that look like one
//
// The target reads the sheet twice, once from a source that returns all
// that CssReader requests and once in the pieces that byte 0 chooses. It
// then reads the same bytes as a `style` attribute, as a media query and as
// a list of font families. What has to hold, whatever the bytes are:
//
//   - the reading ends, and each step calls its source once and requests no
//     more than kChunkBytes;
//   - CssReader reports each rule whole and in order: its beginning, one or
//     more selectors, its declarations and its end, with no part of another
//     rule in between;
//   - a selector has from one to kMaxCompounds parts, no more than
//     kMaxClasses classes and no more than kMaxAttributes attribute tests.
//     Element names and attribute names are in lowercase, every name and
//     value can be read in full, and the selector's parts account for its
//     specificity;
//   - a declaration names a property and a keyword that exist. A number is
//     within kCssMaxNumber, and is not negative where the property cannot
//     be. A list item marker is one of the keywords for a marker, and no
//     other property accepts those keywords. A border's style is one of the
//     keywords for a line style, which no other property accepts, and its
//     width is a length that is not a percentage;
//   - a list of families resolves to a family class: that of the first of
//     its names that has one, and `other` if none does;
//   - CssReader's counts are the counts of what it reported;
//   - the two readings report the same;
//   - a `style` attribute produces declarations and nothing else.

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <utility>

#include "epub/css.h"
#include "fuzz_support.h"

namespace {

using bn::epub::CssAttributeTest;
using bn::epub::CssCombinator;
using bn::epub::CssDropped;
using bn::epub::CssKeyword;
using bn::epub::CssProperty;
using bn::epub::CssReader;
using bn::epub::CssStatus;
using bn::epub::CssUnit;
using bn::epub::CssValue;

constexpr std::array<std::size_t, 8> kSourcePieces = {1024, 1, 2, 7, 64, 255, 1000, 1023};

// Returns the family class of a list of families, computed one name at a
// time as the header describes: the class of the first name that has one,
// with each name classified by itself, or `other` if none has one.
bn::epub::CssFamilyClass ClassNameByName(std::string_view families) noexcept {
  std::array<char, bn::epub::kCssMostFamilyName> name{};
  std::string_view rest = families;
  std::size_t names = 0;
  for (std::string_view one = bn::epub::CssNextFamily(rest, name); !one.empty();
       one = bn::epub::CssNextFamily(rest, name)) {
    BN_FUZZ_CHECK(++names <= families.size(), "the names of a list of families do not end");
    bn::epub::CssFamilyHow how = bn::epub::CssFamilyHow::kNothing;
    const bn::epub::CssFamilyClass familyClass = bn::epub::CssClassOfFamily(one, how);
    BN_FUZZ_CHECK(familyClass <= bn::epub::CssFamilyClass::kOther, "a kind of face there is not");
    BN_FUZZ_CHECK((familyClass == bn::epub::CssFamilyClass::kUnset) == (how == bn::epub::CssFamilyHow::kNothing),
                  "a name's kind of face and what said it do not agree");
    if (familyClass != bn::epub::CssFamilyClass::kUnset) {
      return familyClass;
    }
  }
  return bn::epub::CssFamilyClass::kOther;
}

// Checks every call it receives, and adds each to a digest, to compare one
// reading with another.
class Listener final : public bn::epub::CssHandler {
 public:
  // `hasRules` is false for a `style` attribute, which has none.
  explicit Listener(bool hasRules) noexcept : rules_(hasRules) {}

  void OnRuleBegin() noexcept override {
    BN_FUZZ_CHECK(rules_ && !inRule_, "a rule began inside another, or where there are no rules");
    inRule_ = true;
    selectorsOfRule_ = 0;
    declared_ = false;
    Add(1);
  }

  void OnSelector(const bn::epub::CssSelector& selector) noexcept override {
    BN_FUZZ_CHECK(inRule_ && !declared_, "a selector was told outside a rule, or after what the rule sets");
    ++selectorsOfRule_;
    BN_FUZZ_CHECK(!selector.compounds.empty() && selector.compounds.size() <= CssReader::kMaxCompounds,
                  "a selector has no parts, or more than there is room for");
    std::uint32_t ids = 0;
    std::uint32_t classes = 0;
    std::uint32_t attributes = 0;
    std::uint32_t elements = 0;
    std::uint32_t firstChildren = 0;
    const auto hasCapital = [](std::string_view name) {
      return std::ranges::any_of(name, [](char ch) { return ch >= 'A' && ch <= 'Z'; });
    };
    for (std::size_t i = 0; i < selector.compounds.size(); ++i) {
      const bn::epub::CssCompound& part = selector.compounds[i];
      BN_FUZZ_CHECK(
          (part.combinator == CssCombinator::kFirst) == (i == 0) && part.combinator <= CssCombinator::kAdjacent,
          "a selector's first part is joined to something, or a later one to nothing");
      BN_FUZZ_CHECK(!hasCapital(part.element), "an element's name has a capital in it");
      Add(bn::fuzz::Touch(part.element) + bn::fuzz::Touch(part.id) +
          std::uint32_t{std::to_underlying(part.combinator)});
      ids += part.id.empty() ? 0 : 1;
      elements += part.element.empty() ? 0 : 1;
      for (const std::string_view name : part.classes) {
        BN_FUZZ_CHECK(!name.empty(), "a class with no name");
        Add(bn::fuzz::Touch(name));
        ++classes;
      }
      for (const bn::epub::CssAttribute& attribute : part.attributes) {
        BN_FUZZ_CHECK(!attribute.name.empty() && !hasCapital(attribute.name),
                      "an attribute with no name, or with a capital in its name");
        BN_FUZZ_CHECK(attribute.test <= CssAttributeTest::kContains,
                      "a way of asking of an attribute that there is not");
        BN_FUZZ_CHECK(attribute.test != CssAttributeTest::kPresent || (attribute.value.empty() && !attribute.anyCase),
                      "a value to hold an attribute against, where only its being there was asked");
        Add(bn::fuzz::Touch(attribute.name) + bn::fuzz::Touch(attribute.value) +
            std::uint32_t{std::to_underlying(attribute.test)} + (attribute.anyPrefix ? 16U : 0U) +
            (attribute.anyCase ? 32U : 0U));
        ++attributes;
      }
      firstChildren += part.firstChild ? 1 : 0;
      Add(part.firstChild ? 64U : 0U);
    }
    BN_FUZZ_CHECK(classes <= CssReader::kMaxClasses, "a selector has more classes than there is room for");
    BN_FUZZ_CHECK(attributes <= CssReader::kMaxAttributes, "a selector asks more of attributes than there is room for");
    // The specificity counts each ID, each class, each attribute test, each part
    // with `:first-child` and each element name, and may count more: a repeated
    // `:link` or `:first-child` among the classes, the pseudo-element among the
    // elements.
    const bool pseudo = selector.pseudoElement != bn::epub::CssPseudoElement::kNone;
    BN_FUZZ_CHECK((selector.specificity >> 16U) == ids &&
                      ((selector.specificity >> 8U) & 0xFFU) >= classes + attributes + firstChildren &&
                      (selector.specificity & 0xFFU) == elements + (pseudo ? 1U : 0U),
                  "a selector's rank is not what its parts come to");
    Add(selector.specificity + (7U * std::uint32_t{std::to_underlying(selector.pseudoElement)}));
  }

  void OnDeclaration(const bn::epub::CssDeclaration& declaration) noexcept override {
    BN_FUZZ_CHECK(inRule_ == rules_, "something was set outside a rule, or a `style` attribute had a rule");
    declared_ = true;
    ++declarations;
    const CssValue& value = declaration.value;
    BN_FUZZ_CHECK(std::size_t{std::to_underlying(declaration.property)} < bn::epub::kCssProperties,
                  "a property there is not");
    Add(std::uint32_t{std::to_underlying(declaration.property)} + (declaration.important ? 100U : 0U));
    BN_FUZZ_CHECK(declaration.property != CssProperty::kListStyleType || value.kind == CssValue::Kind::kKeyword,
                  "what stands before an item of a list is not a word");
    BN_FUZZ_CHECK(declaration.property != CssProperty::kWhiteSpace || value.kind == CssValue::Kind::kKeyword,
                  "what becomes of white space is not a word");
    BN_FUZZ_CHECK(declaration.property != CssProperty::kPosition || value.kind == CssValue::Kind::kKeyword,
                  "how an element is placed is not a word");
    BN_FUZZ_CHECK(declaration.property != CssProperty::kTextTransform || value.kind == CssValue::Kind::kKeyword,
                  "how letters are cased is not a word");
    BN_FUZZ_CHECK(declaration.property != CssProperty::kVisibility || value.kind == CssValue::Kind::kKeyword,
                  "whether an element is shown is not a word");
    switch (value.kind) {
      case CssValue::Kind::kKeyword: {
        BN_FUZZ_CHECK(std::size_t{std::to_underlying(value.keyword)} < bn::epub::kCssKeywords,
                      "a keyword there is not");
        const bool marker = value.keyword >= CssKeyword::kDisc && value.keyword <= CssKeyword::kUpperRoman;
        if (declaration.property == CssProperty::kListStyleType) {
          BN_FUZZ_CHECK(marker || value.keyword == CssKeyword::kNone || value.keyword == CssKeyword::kInherit ||
                            value.keyword == CssKeyword::kInitial,
                        "a word before an item of a list that is not one for that");
        } else {
          BN_FUZZ_CHECK(!marker, "a word for what stands before an item of a list, for another property");
        }
        const bool line = value.keyword >= CssKeyword::kHidden && value.keyword <= CssKeyword::kOutset;
        const bool everywhere = value.keyword == CssKeyword::kInherit || value.keyword == CssKeyword::kInitial;
        if (declaration.property == CssProperty::kBorderTopStyle ||
            declaration.property == CssProperty::kBorderBottomStyle) {
          BN_FUZZ_CHECK(line || value.keyword == CssKeyword::kNone || everywhere,
                        "a border's line that is not a word for one");
        } else {
          // `hidden` is also a word for whether an element is shown.
          BN_FUZZ_CHECK(
              !line || (declaration.property == CssProperty::kVisibility && value.keyword == CssKeyword::kHidden),
              "a word for a border's line, for another property");
        }
        const bool seen = value.keyword == CssKeyword::kVisible || value.keyword == CssKeyword::kCollapse;
        if (declaration.property == CssProperty::kVisibility) {
          BN_FUZZ_CHECK(seen || value.keyword == CssKeyword::kHidden || everywhere,
                        "whether an element is shown is not a word for that");
        } else {
          BN_FUZZ_CHECK(!seen, "a word for whether an element is shown, for another property");
        }
        if (declaration.property == CssProperty::kOpacity) {
          BN_FUZZ_CHECK(everywhere, "an opacity that is a word, other than one every property takes");
        }
        if (declaration.property == CssProperty::kBorderTopWidth ||
            declaration.property == CssProperty::kBorderBottomWidth) {
          BN_FUZZ_CHECK(everywhere, "a border's width that is a word, other than one every property takes");
        }
        const bool quote = value.keyword >= CssKeyword::kOpenQuote && value.keyword <= CssKeyword::kNoCloseQuote;
        if (declaration.property == CssProperty::kContent) {
          BN_FUZZ_CHECK(
              quote || value.keyword == CssKeyword::kNone || value.keyword == CssKeyword::kNormal || everywhere,
              "generated content that is not a word for a quote");
        } else {
          BN_FUZZ_CHECK(!quote, "a word for a quote, for another property");
        }
        if (declaration.property == CssProperty::kQuotes) {
          BN_FUZZ_CHECK(value.keyword == CssKeyword::kNone || value.keyword == CssKeyword::kAuto || everywhere,
                        "quotation marks that are not `none` or `auto`");
        }
        const bool spaces = value.keyword >= CssKeyword::kNowrap && value.keyword <= CssKeyword::kBreakSpaces;
        if (declaration.property == CssProperty::kWhiteSpace) {
          BN_FUZZ_CHECK(spaces || value.keyword == CssKeyword::kNormal || everywhere,
                        "white space that is not a word for what becomes of it");
        } else {
          BN_FUZZ_CHECK(!spaces, "a word for what becomes of white space, for another property");
        }
        const bool placed = value.keyword >= CssKeyword::kStatic && value.keyword <= CssKeyword::kSticky;
        if (declaration.property == CssProperty::kPosition) {
          BN_FUZZ_CHECK(placed || everywhere, "a position that is not a word for one");
        } else {
          BN_FUZZ_CHECK(!placed, "a word for a position, for another property");
        }
        if (declaration.property == CssProperty::kTop || declaration.property == CssProperty::kBottom ||
            declaration.property == CssProperty::kLeft) {
          BN_FUZZ_CHECK(value.keyword == CssKeyword::kAuto || everywhere, "an offset that is a word other than `auto`");
        }
        const bool cased = value.keyword >= CssKeyword::kCapitalize && value.keyword <= CssKeyword::kLowercase;
        if (declaration.property == CssProperty::kTextTransform) {
          BN_FUZZ_CHECK(cased || value.keyword == CssKeyword::kNone || everywhere,
                        "a casing of letters that is not a word for one");
        } else {
          BN_FUZZ_CHECK(!cased, "a word for how letters are cased, for another property");
        }
        if (declaration.property == CssProperty::kLetterSpacing) {
          BN_FUZZ_CHECK(value.keyword == CssKeyword::kNormal || everywhere, "a space between letters that is a word");
        }
        BN_FUZZ_CHECK(
            declaration.property != CssProperty::kBeforeContent && declaration.property != CssProperty::kAfterContent,
            "a declaration of a property that only a cascade sets");
        Add(std::uint32_t{std::to_underlying(value.keyword)});
        break;
      }
      case CssValue::Kind::kLength: {
        BN_FUZZ_CHECK(value.unit <= CssUnit::kPercent, "a unit there is not");
        BN_FUZZ_CHECK(value.number >= -bn::epub::kCssMaxNumber && value.number <= bn::epub::kCssMaxNumber,
                      "a number further from zero than a number can be");
        const CssProperty property = declaration.property;
        const bool mayBeBelow = property == CssProperty::kTextIndent || property == CssProperty::kVerticalAlign ||
                                property == CssProperty::kTop || property == CssProperty::kBottom ||
                                property == CssProperty::kLeft || property == CssProperty::kLetterSpacing ||
                                (property >= CssProperty::kMarginTop && property <= CssProperty::kMarginLeft);
        BN_FUZZ_CHECK(mayBeBelow || value.number >= 0, "a number below zero for a property that cannot be");
        if (property == CssProperty::kBorderTopWidth || property == CssProperty::kBorderBottomWidth) {
          BN_FUZZ_CHECK(value.unit != CssUnit::kPercent && value.unit != CssUnit::kNumber,
                        "a border's width that is a percentage or a plain number");
        }
        if (property == CssProperty::kLetterSpacing) {
          BN_FUZZ_CHECK(value.unit != CssUnit::kPercent && value.unit != CssUnit::kNumber,
                        "a space between letters that is a percentage or a plain number");
        }
        if (property == CssProperty::kOpacity) {
          BN_FUZZ_CHECK(value.unit == CssUnit::kNumber && (value.number == 0 || value.number == 1000),
                        "an opacity that is reported as neither 0 nor 1");
        }
        BN_FUZZ_CHECK(property != CssProperty::kBorderTopStyle && property != CssProperty::kBorderBottomStyle,
                      "a border's line that is a length");
        if (property == CssProperty::kFontWeight) {
          BN_FUZZ_CHECK(value.unit == CssUnit::kNumber && value.number >= 1000 && value.number <= 1'000'000 &&
                            value.number % 1000 == 0,
                        "a weight that is not a whole number from 1 to 1000");
        }
        Add(static_cast<std::uint32_t>(value.number) + std::uint32_t{std::to_underlying(value.unit)});
        break;
      }
      case CssValue::Kind::kFamilies: {
        BN_FUZZ_CHECK(declaration.property == CssProperty::kFontFamily, "a list of families for another property");
        // CssNextFamily() returns the names one at a time until none are
        // left, before the list's bytes run out.
        std::array<char, 24> name{};
        std::string_view rest = value.families;
        std::size_t names = 0;
        for (std::string_view one = bn::epub::CssNextFamily(rest, name); !one.empty();
             one = bn::epub::CssNextFamily(rest, name)) {
          BN_FUZZ_CHECK(one.size() <= name.size() && ++names <= value.families.size(),
                        "a family's name is too long, or the names do not end");
          Add(bn::fuzz::Touch(one));
        }
        BN_FUZZ_CHECK(value.familyClass == ClassNameByName(value.families),
                      "a list of families was not given the kind of face of the first of its names that says");
        Add(std::uint32_t{std::to_underlying(value.familyClass)});
        break;
      }
    }
  }

  void OnRuleEnd() noexcept override {
    BN_FUZZ_CHECK(inRule_ && selectorsOfRule_ > 0, "a rule ended that had not begun, or that had no selector");
    inRule_ = false;
    ++rules;
    Add(2);
  }

  void OnImport(std::string_view url) noexcept override {
    BN_FUZZ_CHECK(rules_ && !inRule_ && !url.empty(), "an import inside a rule, or of nothing");
    Add(bn::fuzz::Touch(url) + 3);
  }

  void OnDropped(CssDropped what, std::string_view text) noexcept override {
    BN_FUZZ_CHECK(std::size_t{std::to_underlying(what)} < bn::epub::kCssDroppedKinds,
                  "a kind of thing passed over that there is not");
    ++dropped[std::to_underlying(what)];
    Add(bn::fuzz::Touch(text) + std::uint32_t{std::to_underlying(what)});
  }

  bool InRule() const noexcept { return inRule_; }

  std::uint32_t rules = 0;
  std::uint32_t declarations = 0;
  std::array<std::uint32_t, bn::epub::kCssDroppedKinds> dropped{};
  std::uint32_t digest = 0;  // Every call received, in order.

 private:
  void Add(std::uint32_t value) noexcept { digest = (digest * 31U) + value; }

  bool rules_;
  bool inRule_ = false;
  bool declared_ = false;
  std::uint32_t selectorsOfRule_ = 0;
};

// Reads `sheet`, `pieceBytes` at a call, and returns the listener that
// received CssReader's calls.
Listener Read(std::span<const std::uint8_t> sheet, std::size_t pieceBytes) {
  bn::fuzz::PiecewiseSource source(sheet, pieceBytes);
  Listener listener(true);
  CssReader reader;
  reader.Begin(source, listener);
  std::size_t steps = 0;
  bool more = true;
  while (more) {
    const std::size_t takenBefore = source.Taken();
    const std::size_t callsBefore = source.Calls();
    more = reader.Step();
    ++steps;
    BN_FUZZ_CHECK(source.Calls() - callsBefore == 1 && source.Taken() - takenBefore <= CssReader::kChunkBytes,
                  "a step did not ask its source once, or took more than one piece");
    BN_FUZZ_CHECK(steps <= sheet.size() + 2, "the reading of a sheet does not end");
  }
  BN_FUZZ_CHECK(reader.Status() == CssStatus::kOk && reader.Finished(),
                "a sheet from a source that works was not read");
  BN_FUZZ_CHECK(!reader.Step(), "a reading that was over went on");
  BN_FUZZ_CHECK(!listener.InRule(), "the sheet ended and a rule did not");
  BN_FUZZ_CHECK(reader.Rules() == listener.rules && reader.Declarations() == listener.declarations,
                "the reader's counts of rules and declarations are not what it told");
  for (std::size_t kind = 0; kind < bn::epub::kCssDroppedKinds; ++kind) {
    BN_FUZZ_CHECK(reader.Dropped(static_cast<CssDropped>(kind)) == listener.dropped[kind],
                  "the reader's count of what it passed over is not what it told");
  }
  return listener;
}

}  // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  bn::fuzz::Input input(data, size);
  const unsigned choices = input.Byte();
  const std::span<const std::uint8_t> sheet = input.Rest();

  const Listener whole = Read(sheet, CssReader::kChunkBytes);
  const Listener pieces = Read(sheet, kSourcePieces[choices & 7U]);
  BN_FUZZ_CHECK(
      whole.digest == pieces.digest && whole.rules == pieces.rules && whole.declarations == pieces.declarations,
      "a sheet was read one way in large pieces and another way in small ones");

  // Reads the same bytes as a `style` attribute, as a media query and as a
  // list of families.
  // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): bytes, as the characters they are.
  const std::string_view text(reinterpret_cast<const char*>(sheet.data()), sheet.size());
  Listener attribute(false);
  bn::epub::ReadCssDeclarations(text, attribute);
  BN_FUZZ_CHECK(attribute.rules == 0, "a `style` attribute had a rule");
  (void)bn::epub::CssMediaApplies(text);
  std::array<char, 16> name{};
  std::string_view rest = text;
  std::size_t names = 0;
  while (!bn::epub::CssNextFamily(rest, name).empty()) {
    BN_FUZZ_CHECK(++names <= text.size(), "the names of a list of families do not end");
  }
  BN_FUZZ_CHECK(rest.empty(), "a list of families ended with something left of it");
  bn::epub::CssFamilyHow how = bn::epub::CssFamilyHow::kNothing;
  const bn::epub::CssFamilyClass familyClass = bn::epub::CssClassOfFamilies(text, how);
  BN_FUZZ_CHECK(familyClass == ClassNameByName(text), "a list of families came to another kind of face by itself");
  BN_FUZZ_CHECK((familyClass == bn::epub::CssFamilyClass::kOther) || how != bn::epub::CssFamilyHow::kNothing,
                "a kind of face that nothing is said to have given");
  return 0;
}
