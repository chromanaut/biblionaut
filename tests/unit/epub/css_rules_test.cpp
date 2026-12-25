#include "epub/css_rules.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <random>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "core/byte_source.h"
#include "css_reference.h"
#include "epub/css.h"
#include "epub/document_names.h"
#include "epub/xml.h"

namespace {

using bn::epub::CssCascade;
using bn::epub::CssProperty;
using bn::epub::CssReader;
using bn::epub::CssRules;
using bn::epub::CssStatus;
using bn::epub::CssStyle;
using bn::epub::CssValue;

std::span<const std::uint8_t> Bytes(std::string_view text) {
  // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): characters, as the bytes they are.
  return {reinterpret_cast<const std::uint8_t*>(text.data()), text.size()};
}

std::string Number(std::int32_t thousandths) {
  const std::int64_t size = thousandths < 0 ? -std::int64_t{thousandths} : thousandths;
  std::string out = (thousandths < 0 ? "-" : "") + std::to_string(size / 1000);
  if (size % 1000 != 0) {
    std::string fraction = std::to_string(1000 + (size % 1000)).substr(1);
    while (fraction.back() == '0') {
      fraction.pop_back();
    }
    out += "." + fraction;
  }
  return out;
}

// What a style sets, as "property: value; property: value", in the order
// of the properties.
std::string StyleText(const CssStyle& style) {
  std::string out;
  for (std::size_t i = 0; i < bn::epub::kCssProperties; ++i) {
    const auto property = static_cast<CssProperty>(i);
    if (!style.Has(property)) {
      continue;
    }
    const CssValue& value = style[property];
    std::string text;
    if (value.kind == CssValue::Kind::kKeyword) {
      text = bn::epub::CssKeywordName(value.keyword);
    } else if (value.kind == CssValue::Kind::kLength) {
      text = Number(value.number) + bn::epub::CssUnitName(value.unit);
    } else {
      // The kind of face, followed by any names, which a cascade never returns.
      text = "{" + std::string(bn::epub::CssFamilyClassName(value.familyClass)) + "}" + std::string(value.families);
    }
    out += (out.empty() ? "" : "; ") + std::string(bn::epub::CssPropertyName(property)) + ": " + text;
  }
  return out;
}

// A table of rules, and beside it the reference implementation of the same
// rules, both given the same sheets.
class Book {
 public:
  explicit Book(std::size_t bytes = 65536) : memory_(bytes), rules(memory_) {}

  // Adds a sheet to both, and returns its number.
  std::uint8_t Sheet(std::string_view text) {
    std::uint8_t sheet = 0xFF;
    EXPECT_TRUE(rules.BeginSheet(sheet));
    bn::core::MemoryByteSource source(Bytes(text));
    CssReader reader;
    EXPECT_EQ(reader.Read(source, rules), CssStatus::kOk);
    rules.EndSheet();

    reference.BeginSheet();
    bn::core::MemoryByteSource again(Bytes(text));
    EXPECT_EQ(reader.Read(again, reference), CssStatus::kOk);
    reference.EndSheet();
    return sheet;
  }

  // Adds a sheet to both, but only the selectors that may match something in
  // the document whose names these are to the table.
  void SheetFor(std::string_view text, const bn::epub::DocumentNames& names) {
    class Chooses final : public bn::epub::CssHandler {
     public:
      Chooses(CssRules& rules, const bn::epub::DocumentNames& names) : rules_(rules), names_(names) {}
      void OnRuleBegin() noexcept override { rules_.OnRuleBegin(); }
      void OnSelector(const bn::epub::CssSelector& selector) noexcept override {
        if (names_.MayMatch(selector)) {
          rules_.OnSelector(selector);
        }
      }
      void OnDeclaration(const bn::epub::CssDeclaration& declaration) noexcept override {
        rules_.OnDeclaration(declaration);
      }
      void OnRuleEnd() noexcept override { rules_.OnRuleEnd(); }
      void OnImport(std::string_view /*url*/) noexcept override {}
      void OnDropped(bn::epub::CssDropped /*dropped*/, std::string_view /*text*/) noexcept override {}

     private:
      CssRules& rules_;
      const bn::epub::DocumentNames& names_;
    };
    std::uint8_t sheet = 0xFF;
    EXPECT_TRUE(rules.BeginSheet(sheet));
    bn::core::MemoryByteSource source(Bytes(text));
    CssReader reader;
    Chooses chooses(rules, names);
    EXPECT_EQ(reader.Read(source, chooses), CssStatus::kOk);
    rules.EndSheet();

    reference.BeginSheet();
    bn::core::MemoryByteSource again(Bytes(text));
    EXPECT_EQ(reader.Read(again, reference), CssStatus::kOk);
    reference.EndSheet();
  }

  // Whether the table holds every rule it was given, so that the two can be
  // compared.
  bool Whole() const { return rules.LeftOutForRoom() == 0 && rules.LeftOutForNodes() == 0; }

 private:
  std::vector<std::uint8_t> memory_;

 public:
  CssRules rules;
  bn::test::CssReference reference;
};

// The result of walking through a document.
struct Walked {
  // A line for each element: a space for each element that contains it, its
  // name, then what the cascade set for it in braces, then what it set for its
  // first letter after "first-letter", each only if it set anything.
  std::string lines;
  std::uint32_t tooDeep = 0;
  std::uint32_t tooManyClasses = 0;
  std::uint32_t tooManyTests = 0;
  std::uint64_t mostWork = 0;
  std::uint64_t mostAllowed = 0;  // The most that MostWorkFor() allowed any element,
  std::uint64_t mostLooks = 0;    // and the most that it allowed apart from comparing bytes.
  std::size_t levelBytes = 0;
  bool agreed = true;  // The reference implementation agreed on every element that the two compare.
};

// Walks through `document` with a cascade over the book's rules, given
// `sheets`, and with the reference implementation beside it.
Walked Walk(Book& book, const std::vector<std::uint8_t>& sheets, std::string_view document,
            std::size_t cascadeBytes = 4096) {
  class Walker final : public bn::epub::XmlHandler {
   public:
    Walker(Book& book, CssCascade& cascade, Walked& walked) : book_(book), cascade_(cascade), walked_(walked) {}

    void OnStartElement(std::string_view name, const bn::epub::XmlAttributes& attributes) noexcept override {
      const std::size_t depth = cascade_.Depth();
      CssStyle style;
      CssStyle firstLetter;
      cascade_.Open(name, attributes, style, firstLetter);

      std::vector<std::pair<std::string, std::string>> pairs;
      pairs.reserve(attributes.Count());
      std::size_t bytes = name.size();
      for (std::size_t i = 0; i < attributes.Count(); ++i) {
        pairs.emplace_back(attributes.Name(i), attributes.Value(i));
        bytes += attributes.Name(i).size() + attributes.Value(i).size();
      }
      const auto most = [this, &attributes, depth](std::size_t compared) {
        return CssCascade::MostWorkFor(book_.rules.Names(), book_.rules.Nodes(), book_.rules.Selectors(),
                                       attributes.Count(), compared, depth);
      };
      EXPECT_LE(cascade_.Work(), most(bytes));
      walked_.mostAllowed = std::max(walked_.mostAllowed, most(bytes));
      walked_.mostLooks = std::max(walked_.mostLooks, most(0));

      CssStyle plain;
      CssStyle plainFirstLetter;
      book_.reference.Open(name, pairs, plain, plainFirstLetter);
      // The two can be compared only if the table holds every rule. The reference
      // implementation makes every test, however much work that is, so they can
      // differ on an element for which the cascade does not, and on every
      // element after that one, whose rules may test it.
      if (book_.Whole() && cascade_.TooManyTests() == 0 &&
          (!bn::test::CssReference::Same(style, plain) ||
           !bn::test::CssReference::Same(firstLetter, plainFirstLetter))) {
        walked_.agreed = false;
        ADD_FAILURE() << "for <" << name << "> at depth " << depth << " the cascade has {" << StyleText(style)
                      << "} first-letter {" << StyleText(firstLetter) << "}, and the reference implementation has {"
                      << StyleText(plain) << "} first-letter {" << StyleText(plainFirstLetter) << "}";
      }

      walked_.lines += std::string(depth, ' ') + std::string(name);
      if (style.set != 0) {
        walked_.lines += " {" + StyleText(style) + "}";
      }
      if (firstLetter.set != 0) {
        walked_.lines += " first-letter {" + StyleText(firstLetter) + "}";
      }
      walked_.lines += '\n';
    }
    void OnEndElement(std::string_view /*name*/) noexcept override {
      cascade_.Close();
      book_.reference.Close();
    }
    void OnText(std::string_view /*text*/) noexcept override {}
    void OnEntity(std::string_view /*name*/) noexcept override {}

   private:
    Book& book_;
    CssCascade& cascade_;
    Walked& walked_;
  };

  Walked walked;
  std::vector<std::uint8_t> cascadeMemory(cascadeBytes);
  CssCascade cascade(book.rules, cascadeMemory);
  cascade.Begin(sheets);
  book.reference.Begin(sheets, cascade.Levels());
  walked.levelBytes = cascade.LevelBytes();

  std::vector<std::uint8_t> parserMemory(65536);
  bn::epub::XmlParser parser(parserMemory);
  bn::core::MemoryByteSource source(Bytes(document));
  Walker walker(book, cascade, walked);
  EXPECT_EQ(parser.Parse(source, walker), bn::epub::XmlStatus::kOk) << document;
  EXPECT_EQ(cascade.Depth(), 0U);
  walked.tooDeep = cascade.TooDeep();
  walked.tooManyClasses = cascade.TooManyClasses();
  walked.tooManyTests = cascade.TooManyTests();
  walked.mostWork = cascade.MostWork();
  return walked;
}

// Returns what one sheet sets for each element of a document.
std::string Styles(std::string_view sheet, std::string_view document) {
  Book book;
  const std::uint8_t number = book.Sheet(sheet);
  EXPECT_TRUE(book.Whole());
  return Walk(book, {number}, document).lines;
}

TEST(CssCascade, ReturnsWhatTheRulesThatMatchAnElementSet) {
  EXPECT_EQ(Styles("p { margin-top: 1em } .note { text-indent: 0 } #x { float: left } div { display: block }",
                   "<div><p class='note' id='x'/><p/><span class='note'>text</span></div>"),
            "div {display: block}\n"
            " p {text-indent: 0px; margin-top: 1em; float: left}\n"
            " p {margin-top: 1em}\n"
            " span {text-indent: 0px}\n");
  // Every condition of a selector's last part has to match.
  EXPECT_EQ(Styles("p.a.b#x { float: left }",
                   "<d><p class='a b' id='x'/><p class='b a c' id='x'/><p class='a' id='x'/><p class='a b'/>"
                   "<q class='a b' id='x'/><p class='a b' id='y'/></d>"),
            "d\n p {float: left}\n p {float: left}\n p\n p\n q\n p\n");
  // With no rules, or with none that match anything, the cascade sets nothing.
  EXPECT_EQ(Styles("", "<a><b/></a>"), "a\n b\n");
  EXPECT_EQ(Styles("p { margin: 0 }", "<a><b/></a>"), "a\n b\n");
}

TEST(CssCascade, MatchesAnElementsNameInAnyCaseAndItsClassesAndIdExactly) {
  EXPECT_EQ(Styles("P { float: left } .Note { float: right } #Top { width: 1px }",
                   "<d><P/><p/><p class='note'/><p class='Note'/><i id='top'/><i id='Top'/></d>"),
            "d\n P {float: left}\n p {float: left}\n p {float: left}\n p {float: right}\n i\n i {width: 1px}\n");
}

TEST(CssCascade, LetsTheSelectorWithHigherSpecificityWin) {
  // An id wins over a class, and a class over an element's name, wherever each
  // is written.
  EXPECT_EQ(Styles("#x { float: left } .a { float: right } p { float: none }",
                   "<d><p class='a' id='x'/><p class='a'/><p/></d>"),
            "d\n p {float: left}\n p {float: right}\n p {float: none}\n");
  // More of the same kind win over fewer, and an attribute test counts as a
  // class.
  EXPECT_EQ(Styles("p.a.b { width: 2px } p.a { width: 1px } div p { height: 2px } p { height: 1px } "
                   "p[lang] { text-indent: 2px } p.a { text-indent: 1px } p { text-indent: 0 }",
                   "<div><p class='a b' lang='en'/></div>"),
            "div\n p {text-indent: 1px; width: 2px; height: 2px}\n");
  // One of a higher kind wins over any number of a lower kind: a class over
  // eight element names, and an id over as many classes as a selector can have,
  // with `:link`, which counts as a class each time it is written, written as
  // often as there is room for it. It tests for an `href` once.
  std::string links;
  for (int i = 0; i < 190; ++i) {
    links += ":link";
  }
  EXPECT_EQ(Styles(".a { float: left } a a a a a a a p { float: right } #x { width: 1px } "
                   "p.a.a.a.a.a.a.a.a.a.a.a.a[b][b][b][b][b][b][b]" +
                       links + " { width: 2px; height: 2px }",
                   "<a><a><a><a><a><a><a><p class='a' id='x' b='' href=''/></a></a></a></a></a></a></a>"),
            "a\n a\n  a\n   a\n    a\n     a\n      a\n       p {float: left; width: 1px; height: 2px}\n");
}

TEST(CssCascade, LetsTheLaterDeclarationWinBetweenSelectorsOfEqualSpecificity) {
  EXPECT_EQ(Styles(".a { float: left } .b { float: right }", "<d><p class='a b'/><p class='b a'/></d>"),
            "d\n p {float: right}\n p {float: right}\n");
  EXPECT_EQ(
      Styles(".b { float: left } .a { float: right } .b { width: 1px } p { width: 2px }", "<d><p class='a b'/></d>"),
      "d\n p {float: right; width: 1px}\n");
  // Within one rule, the same: the last declaration wins, unless an earlier one
  // is important.
  EXPECT_EQ(Styles("p { float: left; float: right; width: 1px !important; width: 2px; margin: 1px; margin-top: 2px }",
                   "<p/>"),
            "p {margin-top: 2px; margin-right: 1px; margin-bottom: 1px; margin-left: 1px; float: right; width: 1px}\n");
}

TEST(CssCascade, LetsImportantDeclarationsWinOverSpecificityAndOrder) {
  EXPECT_EQ(Styles("p { float: left !important; width: 1px !important } #x { float: right; width: 2px !important } "
                   ".a { float: none }",
                   "<p class='a' id='x'/>"),
            "p {float: left; width: 2px}\n");
}

TEST(CssCascade, PrefersAnElementsStyleAttributeToRulesExceptImportantOnes) {
  EXPECT_EQ(Styles("#x { float: left; width: 1px !important; height: 1px !important }",
                   "<d><p id='x' style='float: right; width: 2px; height: 2px !important; text-indent: 1em; "
                   "text-indent: 2em; color: red'/><p style='margin: 0 1px'/><p style=''/></d>"),
            "d\n"
            " p {text-indent: 2em; float: right; width: 1px; height: 2px}\n"
            " p {margin-top: 0px; margin-right: 1px; margin-bottom: 0px; margin-left: 1px}\n"
            " p\n");
}

TEST(CssCascade, ReturnsEveryKindOfValueAsTheSheetWroteIt) {
  EXPECT_EQ(Styles("p { font-family: Georgia, \"Times New Roman\" , serif; font-weight: 700; line-height: 1.25; "
                   "margin: -0.5em 12pt 150% 0; text-indent: 40000px; width: 32.768px; height: 32.767px; "
                   "font-size: larger; padding-top: 0.001rem }",
                   "<p/>"),
            "p {font-weight: 700; font-family: {serif}; font-size: larger; "
            "line-height: 1.25; text-indent: 40000px; margin-top: -0.5em; margin-right: 16px; margin-bottom: 150%; "
            "margin-left: 0px; padding-top: 0.001rem; width: 32.768px; height: 32.767px}\n");
}

TEST(CssCascade, ReturnsAListOfFamiliesAsTheFamilyClassItResolvesTo) {
  EXPECT_EQ(
      Styles("p { font-family: \"No Such Face\", 'Courier New', serif } i { font-family: \"Trade Gothic LT Std\" } "
             "b { font-family: Zapfino } u { font-family: \"A Face Nothing Knows\" } "
             "s { font: italic 1em/1 Georgia } q { font-family: inherit } "
             "p::first-letter { font-family: Wingdings }",
             "<d><p/><i/><b/><u/><s/><q/><em/></d>"),
      "d\n"
      " p {font-family: {mono}} first-letter {font-family: {other}}\n"
      " i {font-family: {sans}}\n"
      " b {font-family: {script}}\n"
      " u {font-family: {other}}\n"
      " s {font-style: italic; font-weight: normal; font-variant: normal; font-family: {serif}; font-size: 1em; "
      "line-height: 1; font-variant-numeric: normal}\n"
      " q {font-family: inherit}\n"
      " em\n");
  // The cascade returns an element's own `style` the same way, and the `style`
  // wins.
  EXPECT_EQ(Styles("p { font-family: Georgia }",
                   "<d><p style='font-family: \"Letter Gothic\", serif'/><p style=\"font: 1em 'Gill Sans'\"/></d>"),
            "d\n"
            " p {font-family: {mono}}\n"
            " p {font-style: normal; font-weight: normal; font-variant: normal; font-family: {sans}; font-size: 1em; "
            "line-height: normal; font-variant-numeric: normal}\n");
}

TEST(CssCascade, ReturnsTheMarkerTypeOfAListItem) {
  // The last of the properties, by its own name and by the shorthand that sets
  // three things at once; from a rule, and from an element's own `style`.
  EXPECT_EQ(Styles("ol.toc { list-style-type: none } ul { list-style: square inside } "
                   "ol { list-style-type: lower-latin; height: 1px } li.x { list-style: inherit }",
                   "<d><ol class='toc'><li/></ol><ul><li class='x'/></ul>"
                   "<ol style='list-style: url(dot.png) upper-roman'/><ol style='list-style-type: lower-greek'/></d>"),
            "d\n"
            " ol {height: 1px; list-style-type: none}\n"
            "  li\n"
            " ul {list-style-type: square}\n"
            "  li {list-style-type: inherit}\n"
            " ol {height: 1px; list-style-type: upper-roman}\n"
            " ol {height: 1px; list-style-type: lower-alpha}\n");
}

TEST(CssRules, StoresAListOfFamiliesAsOneByteAndNoneOfItsNames) {
  Book shortName;
  (void)shortName.Sheet("p { font-family: x }");
  Book longNames;
  (void)longNames.Sheet(
      "p { font-family: \"A Face With A Very Long Name Indeed\", \"And Another After It\", Georgia, "
      "'Times New Roman', serif }");
  EXPECT_EQ(longNames.rules.Bytes(), shortName.rules.Bytes());
  EXPECT_EQ(longNames.rules.Names(), 1U) << "the element's name, and no family's";
  // It uses as many bytes as a keyword does: the property, the form and a
  // byte.
  Book word;
  (void)word.Sheet("p { font-style: italic }");
  EXPECT_EQ(shortName.rules.Bytes(), word.rules.Bytes());
}

TEST(CssCascade, MatchesASelectorAgainstAnElementsAncestors) {
  // Inside, at any depth; and directly inside.
  EXPECT_EQ(Styles("div p { float: left } div > p { width: 1px } section div i { height: 1px }",
                   "<section><p/><div><p><i/></p><q><p/></q></div></section>"),
            "section\n p\n div\n  p {float: left; width: 1px}\n   i {height: 1px}\n  q\n   p {float: left}\n");
  // The nearest element that matches is not always the right one: here the
  // nearest `b` is not directly inside an `a`, and one further out is.
  EXPECT_EQ(Styles("a > b c { float: left } a > b > c d { width: 1px }",
                   "<a><b><x><b><c><y><c><d/></c></y></c></b></x></b></a>"),
            "a\n b\n  x\n   b\n    c {float: left}\n     y\n      c {float: left}\n       d\n");
  EXPECT_EQ(Styles("a > b > c d { width: 1px }", "<a><b><c><b><c><d/></c></b></c></b></a>"),
            "a\n b\n  c\n   b\n    c\n     d {width: 1px}\n");
  // Nothing is outside the outermost element.
  EXPECT_EQ(Styles("a a { float: left } a > a { width: 1px } * > a { height: 1px }", "<a><a/></a>"),
            "a\n a {float: left; width: 1px; height: 1px}\n");
}

TEST(CssCascade, MatchesASelectorAgainstAnElementsPrecedingSiblings) {
  // The element directly before, with or without text between them, inside the
  // same element; never an element's parent, nor one inside another element.
  EXPECT_EQ(Styles("h2 + p { text-indent: 0 }",
                   "<d><h2/><p/><p/><h2/>text<p/><h2><p/></h2><q><h2/></q><p/><h2/><i/><p/></d>"),
            "d\n h2\n p {text-indent: 0px}\n p\n h2\n p {text-indent: 0px}\n h2\n  p\n q\n  h2\n p\n h2\n i\n p\n");
  // As many before it as the selector names.
  EXPECT_EQ(Styles("hgroup > h2 + p + p + p + p { float: left } h2 + p + p { width: 1px } p + p { height: 1px }",
                   "<hgroup><h2/><p/><p/><p/><p/><p/></hgroup>"),
            "hgroup\n h2\n p\n p {width: 1px; height: 1px}\n p {height: 1px}\n p {float: left; height: 1px}\n"
            " p {height: 1px}\n");
  // The element before an element that contains it; and nothing comes before
  // the very first element.
  EXPECT_EQ(Styles("tr + tr td { float: left } i + tr > td + td { width: 1px } * + table { height: 1px }",
                   "<table><tr><td/></tr><tr><td/><td/></tr><i/><tr><td/><td/></tr></table>"),
            "table\n tr\n  td\n tr\n  td {float: left}\n  td {float: left}\n i\n tr\n  td\n  td {width: 1px}\n");
}

TEST(CssCascade, MatchesFirstChildOnAnElementThatNoneComesBeforeInItsParent) {
  // Whatever text comes before it; and the outermost element comes first too.
  EXPECT_EQ(Styles("p:first-child { float: left } :first-child { width: 1px }",
                   "<d>text<p><i/><i/></p><p><q><p/></q></p><q/><p/></d>"),
            "d {width: 1px}\n p {float: left; width: 1px}\n  i {width: 1px}\n  i\n p\n  q {width: 1px}\n"
            "   p {float: left; width: 1px}\n q\n p\n");
  // In any part of a selector, and beside the part's other conditions.
  EXPECT_EQ(Styles("tr:first-child td { float: left } td:first-child + td { width: 1px } "
                   "p.a:first-child, p.b:first-child { height: 1px }",
                   "<d><tr><td/><td/><td/></tr><tr><td/><td/></tr><q><p class='a'/><p class='b'/></q></d>"),
            "d\n tr\n  td {float: left}\n  td {float: left; width: 1px}\n  td {float: left}\n tr\n  td\n"
            "  td {width: 1px}\n q\n  p {height: 1px}\n  p\n");
  // Under a rule that styles the paragraphs without it, as books style the
  // first paragraph of a chapter.
  EXPECT_EQ(Styles("div p:first-child { text-indent: 0 } div p { text-indent: 1em }", "<div><p/><p/></div>"),
            "div\n p {text-indent: 0px}\n p {text-indent: 1em}\n");
}

TEST(CssCascade, AppliesEachAttributeTestOfASelector) {
  const std::string document =
      "<d><p/><p a=''/><p a='x'/><p a='x y'/><p a='y x-z'/><p a='x-z'/><p a='xz'/><p a='zx'/><p a='X'/></d>";
  const auto which = [&document](std::string_view selector) {
    // Which of the nine it matches, as a row of marks.
    const std::string lines = Styles(std::string(selector) + " { float: left }", document);
    std::string marks;
    for (std::size_t at = lines.find("\n p"); at != std::string::npos; at = lines.find("\n p", at + 1)) {
      marks += lines.compare(at + 3, 2, " {") == 0 ? 'x' : '.';
    }
    return marks;
  };
  EXPECT_EQ(which("[a]"), ".xxxxxxxx");
  EXPECT_EQ(which("[a=x]"), "..x......");
  EXPECT_EQ(which("[a='']"), ".x.......");
  EXPECT_EQ(which("[a~=x]"), "..xx.....");
  EXPECT_EQ(which("[a~='x y']"), ".........");
  EXPECT_EQ(which("[a~='']"), ".........");
  EXPECT_EQ(which("[a|=x]"), "..x..x...");
  EXPECT_EQ(which("[a^=x]"), "..xx.xx..");
  EXPECT_EQ(which("[a$=x]"), "..x....x.");
  EXPECT_EQ(which("[a*=x]"), "..xxxxxx.");
  EXPECT_EQ(which("[a^='']"), ".........");
  EXPECT_EQ(which("[a$='']"), ".........");
  EXPECT_EQ(which("[a*='']"), ".........");
  // The value's letters in any case, if the selector specifies it.
  EXPECT_EQ(which("[a=x i]"), "..x.....x");
  EXPECT_EQ(which("[a~=X i]"), "..xx....x");
  EXPECT_EQ(which("[a*=Z i]"), "....xxxx.");
  // More than one attribute test: all of them must match.
  EXPECT_EQ(which("[a^=x][a$=z]"), ".....xx..");
  EXPECT_EQ(which("[a][b]"), ".........");
}

TEST(CssCascade, AppliesALinkRuleOnlyToAnElementWithAnHref) {
  // A link, the target of a link, which has no `href`, and a link to the
  // document itself, with or without the element's name.
  EXPECT_EQ(Styles("a:link { float: left } :link { width: 1px }", "<p><a href='#n1'/><a id='n1'/><a href=''/></p>"),
            "p\n a {float: left; width: 1px}\n a\n a {float: left; width: 1px}\n");
}

TEST(CssCascade, MatchesAnAttributesNameWithItsPrefixAsADocumentWritesIt) {
  EXPECT_EQ(Styles("[epub|type~=chapter] { float: left } [type] { width: 1px } [*|type] { height: 1px } "
                   "[LANG] { text-indent: 0 }",
                   "<d xmlns:epub='e' xmlns:o='o'><p epub:type='a chapter'/><p type='chapter'/>"
                   "<p o:type='chapter' Lang='en'/><p EPUB:TYPE='chapter'/></d>"),
            "d\n p {float: left; height: 1px}\n p {width: 1px; height: 1px}\n p {text-indent: 0px; height: 1px}\n"
            " p {float: left; height: 1px}\n");
}

TEST(CssCascade, TestsEveryElementAgainstSelectorsThatNameNoElementClassOrId) {
  EXPECT_EQ(
      Styles("* { float: left } [hidden] { width: 1px } *[hidden] > * { height: 1px }", "<d><p hidden=''><i/></p></d>"),
      "d {float: left}\n p {float: left; width: 1px}\n  i {float: left; height: 1px}\n");
}

TEST(CssCascade, KeepsAFirstLettersStyleSeparate) {
  EXPECT_EQ(Styles("p.first::first-letter { float: left; font-size: 3em } p { font-size: 1em } "
                   "div > p::first-letter { line-height: 1 } p:first-letter { font-size: 2em }",
                   "<div><p class='first' style='float: right'/><p/></div>"),
            "div\n"
            " p {font-size: 1em; float: right} first-letter {font-size: 3em; line-height: 1; float: left}\n"
            " p {font-size: 1em} first-letter {font-size: 2em; line-height: 1}\n");
}

TEST(CssCascade, ReturnsWhatABeforeAndAnAfterGenerateWithTheElementsStyle) {
  // A `::before` or an `::after` sets only what it generates, and the element
  // itself sets anything but that, in the same rule or another.
  EXPECT_EQ(Styles("q::before { content: none; font-size: 2em } q::after { content: close-quote } "
                   "q { content: open-quote; quotes: none } p:before, i { content: no-open-quote; font-style: italic }",
                   "<p><q/><i/></p>"),
            "p {::before content: no-open-quote}\n"
            " q {quotes: none; ::before content: none; ::after content: close-quote}\n"
            " i {font-style: italic}\n");
  // The later of two rules wins, and the more specific, as for any property.
  EXPECT_EQ(Styles("q.x::after { content: no-close-quote } q::after { content: none } q::after { content: inherit }",
                   "<p><q class='x'/><q/></p>"),
            "p\n q {::after content: no-close-quote}\n q {::after content: inherit}\n");
}

TEST(CssCascade, AppliesOnlyTheSheetsItsCallerPasses) {
  Book book;
  const std::uint8_t first = book.Sheet("p { float: left; width: 1px }");
  const std::uint8_t second = book.Sheet("p { float: right } div p { height: 1px }");
  const std::uint8_t third = book.Sheet("p { float: none; text-indent: 0 }");
  EXPECT_EQ(first, 0);
  EXPECT_EQ(second, 1);
  EXPECT_EQ(third, 2);
  const std::string_view document = "<div><p/></div>";
  EXPECT_EQ(Walk(book, {first}, document).lines, "div\n p {float: left; width: 1px}\n");
  EXPECT_EQ(Walk(book, {second}, document).lines, "div\n p {float: right; height: 1px}\n");
  EXPECT_EQ(Walk(book, {}, document).lines, "div\n p\n");
  // A sheet given later wins over one given earlier, whichever was added to the
  // table first, unless a selector of the earlier sheet has a higher
  // specificity.
  EXPECT_EQ(Walk(book, {first, second, third}, document).lines,
            "div\n p {text-indent: 0px; float: none; width: 1px; height: 1px}\n");
  EXPECT_EQ(Walk(book, {third, second, first}, document).lines,
            "div\n p {text-indent: 0px; float: left; width: 1px; height: 1px}\n");
  EXPECT_EQ(Walk(book, {third, first}, document).lines, "div\n p {text-indent: 0px; float: left; width: 1px}\n");
  // A sheet given twice counts as if it were given only in its last place, and
  // the cascade skips a number that belongs to no sheet.
  EXPECT_EQ(Walk(book, {first, third, first}, document).lines, "div\n p {text-indent: 0px; float: left; width: 1px}\n");
  EXPECT_EQ(Walk(book, {9, first, 200}, document).lines, "div\n p {float: left; width: 1px}\n");
}

TEST(CssCascade, ExaminesOnlyAFixedNumberOfAnElementsClasses) {
  std::string classes;
  for (std::size_t i = 0; i < CssCascade::kMaxClasses; ++i) {
    classes += "c" + std::to_string(i) + (i % 2 == 0 ? " " : "\t\n");
  }
  Book book;
  const std::uint8_t sheet = book.Sheet(".c0 { float: left } .c15 { width: 1px } .late { height: 1px }");
  const Walked within = Walk(book, {sheet}, "<p class='" + classes + "'/>");
  EXPECT_EQ(within.lines, "p {float: left; width: 1px}\n");
  EXPECT_EQ(within.tooManyClasses, 0U);
  const Walked over = Walk(book, {sheet}, "<d><p class='" + classes + " late'/><p class='late'/></d>");
  EXPECT_EQ(over.lines, "d\n p {float: left; width: 1px}\n p {height: 1px}\n");
  EXPECT_EQ(over.tooManyClasses, 1U);
  // A class written twice is examined twice but counts once: the cascade tries
  // the selectors kept under it once, however often it is written.
  EXPECT_EQ(Walk(book, {sheet}, "<p class='c0 c0  c0 c15'/>").lines, "p {float: left; width: 1px}\n");
  std::string many;
  for (int i = 0; i < 100; ++i) {
    many += ".again.x" + std::to_string(i) + " { margin: 0 }\n";
  }
  Book repeated;
  const std::uint8_t number = repeated.Sheet(many);
  const std::uint64_t once = Walk(repeated, {number}, "<p class='again'/>").mostWork;
  const std::uint64_t often = Walk(repeated, {number}, "<p class='again again again again again again'/>").mostWork;
  EXPECT_GE(once, 100U);
  EXPECT_LT(often, once + 100);
}

TEST(CssCascade, KeepsOnlyTwoBitsPerNodeForEachOpenElement) {
  Book book;
  // No selector tests the elements around the one it styles: the cascade keeps
  // nothing, and no depth is too deep.
  const std::uint8_t plain = book.Sheet("p { float: left } .a { width: 1px }");
  EXPECT_EQ(book.rules.Nodes(), 0U);
  std::string deep;
  for (int i = 0; i < 200; ++i) {
    deep += "<p>";
  }
  for (int i = 0; i < 200; ++i) {
    deep += "</p>";
  }
  const Walked nothingKept = Walk(book, {plain}, deep, 0);
  EXPECT_EQ(nothingKept.levelBytes, 0U);
  EXPECT_EQ(nothingKept.tooDeep, 0U);

  // "div" and "div p" are two nodes, however many selectors test them.
  const std::uint8_t around =
      book.Sheet("div p { float: right } div > i { height: 1px } div p + q, div p + i { width: 2px }");
  EXPECT_EQ(book.rules.Nodes(), 2U);
  EXPECT_EQ(Walk(book, {plain, around}, "<div><p/></div>").levelBytes, 2U);
}

TEST(CssCascade, AppliesTheRulesThatTestOnlyTheElementItselfToAnElementTooDeepToKeep) {
  Book book;
  const std::uint8_t sheet = book.Sheet(
      "p { float: left } d p { width: 1px } d > p { height: 1px } "
      "p + p { text-indent: 0 } p > i { line-height: 1 } p i { font-size: 1em }");
  // Room for two open elements: the cascade does not keep the element three
  // deep, though it still tests that element against the two outside it. It
  // tests an element inside that one only on what the element itself shows.
  const std::string_view document = "<d><p><i/><i/><p><i/></p></p><p/><p/></d>";
  const Walked roomy = Walk(book, {sheet}, document);
  EXPECT_EQ(roomy.tooDeep, 0U);
  EXPECT_EQ(roomy.lines,
            "d\n"
            " p {float: left; width: 1px; height: 1px}\n"
            "  i {font-size: 1em; line-height: 1}\n"
            "  i {font-size: 1em; line-height: 1}\n"
            "  p {float: left; width: 1px}\n"
            "   i {font-size: 1em; line-height: 1}\n"
            " p {text-indent: 0px; float: left; width: 1px; height: 1px}\n"
            " p {text-indent: 0px; float: left; width: 1px; height: 1px}\n");
  const Walked tight = Walk(book, {sheet}, document, 2 * roomy.levelBytes);
  EXPECT_EQ(tight.tooDeep, 4U);
  EXPECT_EQ(tight.lines,
            "d\n"
            " p {float: left; width: 1px; height: 1px}\n"
            "  i {font-size: 1em; line-height: 1}\n"
            "  i {font-size: 1em; line-height: 1}\n"
            "  p {float: left; width: 1px}\n"
            "   i\n"
            " p {text-indent: 0px; float: left; width: 1px; height: 1px}\n"
            " p {text-indent: 0px; float: left; width: 1px; height: 1px}\n");
  // With room for one, the cascade does not remember an element for the element
  // after it.
  const Walked one = Walk(book, {sheet}, document, roomy.levelBytes);
  EXPECT_EQ(one.lines,
            "d\n"
            " p {float: left; width: 1px; height: 1px}\n"
            "  i\n"
            "  i\n"
            "  p {float: left}\n"
            "   i\n"
            " p {float: left; width: 1px; height: 1px}\n"
            " p {float: left; width: 1px; height: 1px}\n");
  // With room for none, every element is too deep.
  const Walked none = Walk(book, {sheet}, document, 0);
  EXPECT_EQ(none.tooDeep, 8U);
  EXPECT_EQ(none.lines, "d\n p {float: left}\n  i\n  i\n  p {float: left}\n   i\n p {float: left}\n p {float: left}\n");
}

TEST(CssCascade, IgnoresRulesAddedSinceTheDocumentBegan) {
  Book book;
  const std::uint8_t first = book.Sheet("p { float: left }");
  std::vector<std::uint8_t> memory(1024);
  CssCascade cascade(book.rules, memory);
  const std::array<std::uint8_t, 2> sheets = {0, 1};
  cascade.Begin(sheets);
  const std::uint8_t second = book.Sheet("p { width: 1px } d p { height: 1px } * { text-indent: 0 }");
  EXPECT_EQ(first, 0);
  EXPECT_EQ(second, 1);
  const bn::epub::XmlAttributes none(nullptr);
  CssStyle style;
  CssStyle firstLetter;
  cascade.Open("d", none, style, firstLetter);
  EXPECT_EQ(StyleText(style), "");
  cascade.Open("p", none, style, firstLetter);
  EXPECT_EQ(StyleText(style), "float: left");
  cascade.Close();
  cascade.Close();
  cascade.Begin(sheets);
  cascade.Open("d", none, style, firstLetter);
  cascade.Open("p", none, style, firstLetter);
  EXPECT_EQ(StyleText(style), "text-indent: 0px; float: left; width: 1px; height: 1px");
  // Closing more than was opened does nothing.
  cascade.Close();
  cascade.Close();
  cascade.Close();
  EXPECT_EQ(cascade.Depth(), 0U);
}

TEST(CssCascade, DoesNoMoreWorkForAnElementThanMostWorkForAllows) {
  // Forty selectors that the cascade has to try a `p` against. Each tests eight
  // things of an element far outside it, which makes forty nodes that the
  // cascade tries every element against. Each also requires six elements
  // directly inside one another on the way out, which the cascade has to look
  // for at every depth.
  std::string sheet;
  for (int i = 0; i < 40; ++i) {
    sheet += "[z][z][z][z][z][z][z][w" + std::to_string(i) + "] > a > a > a > a > a > a p { margin: 0 }\n";
  }
  Book book;
  const std::uint8_t number = book.Sheet(sheet);
  ASSERT_TRUE(book.Whole());
  EXPECT_EQ(book.rules.Nodes(), 41U);
  // A `p` thirty deep in `a` elements, with thirty attributes of which the one
  // tested is the last, so that each test examines them all.
  std::string document = "<r>";
  for (int i = 0; i < 30; ++i) {
    document += "<a>";
  }
  document += "<p";
  for (int i = 0; i < 29; ++i) {
    document += " n" + std::to_string(i) + "=''";
  }
  document += " z=''/>";
  for (int i = 0; i < 30; ++i) {
    document += "</a>";
  }
  document += "</r>";
  const Walked walked = Walk(book, {number}, document);
  EXPECT_TRUE(walked.agreed);
  // The bound that MostWorkFor() states is within twice what such a document
  // needs, so it is not so loose that it means nothing. That is the bound
  // without the bytes: the tests compare hardly any here.
  EXPECT_LE(walked.mostWork, walked.mostAllowed);
  EXPECT_GT(walked.mostWork * 2, walked.mostLooks);
}

TEST(CssCascade, ComparesNoMoreBytesOfAnElementThanMostWorkForAllows) {
  // Rules that each look eight times for a value of 111 a's and a b in every
  // attribute named `t`, with any prefix or none, and an element with three
  // such attributes: two of a's alone, and one that ends as the rules ask. The
  // value matches as far as its last byte at every place in the first two.
  const std::string asked = std::string(111, 'a') + "b";
  const auto rules = [](const std::string& test, int count) {
    std::string sheet;
    for (int i = 0; i < count; ++i) {
      for (int j = 0; j < 8; ++j) {
        sheet += test;
      }
      sheet += " { float: left }\n";
    }
    return sheet;
  };
  const auto document = [](std::size_t length) {
    const std::string as(length, 'a');
    return "<d xmlns:u='u' xmlns:v='v'><p t='" + as + "c' u:t='" + as + "c' v:t='" + as + "b'/></d>";
  };
  for (const char* const anyCase : {"", " i"}) {
    Book book;
    const std::uint8_t number = book.Sheet(rules("[*|t*=" + asked + anyCase + "]", 12));
    ASSERT_TRUE(book.Whole());
    // An element with values about as long as the rules ask for: the bound is
    // within three times what it needs.
    const Walked close = Walk(book, {number}, document(130));
    EXPECT_EQ(close.lines, "d\n p {float: left}\n");
    EXPECT_GT(close.mostWork * 3, close.mostAllowed);
    // Each value nine times as long: less than nine times the work.
    const Walked wide = Walk(book, {number}, document(1170));
    EXPECT_EQ(wide.lines, "d\n p {float: left}\n");
    EXPECT_LT(wide.mostWork, close.mostWork * 9);
    EXPECT_EQ(wide.tooManyTests, 0U);
  }
  // The other tests, for the same value and in a value of such words.
  std::string words;
  for (int i = 0; i < 9; ++i) {
    words += std::string(111, 'a') + "c ";
  }
  const std::string last = words + asked;
  const std::string dashed = asked + "-" + words;
  for (const char* const test : {"", "~", "|", "^", "$"}) {
    Book book;
    const std::uint8_t number = book.Sheet(rules(std::string("[*|t") + test + "=" + asked + " i]", 40));
    EXPECT_TRUE(Walk(book, {number}, document(111)).agreed) << test;
    EXPECT_TRUE(Walk(book, {number}, "<p t='" + last + "'/>").agreed) << test;
    EXPECT_TRUE(Walk(book, {number}, "<p t='" + words + "'/>").agreed) << test;
    EXPECT_TRUE(Walk(book, {number}, "<p t='" + dashed + "'/>").agreed) << test;
  }
  // And names that are alike as far as their last letters: an element's, its
  // id, its classes and its attributes'.
  std::string sheet;
  for (char letter = 'a'; letter <= 'z'; ++letter) {
    const std::string name = std::string(60, 'n') + letter;
    for (const char* const before : {"", ", #", ", .", ", ["}) {
      sheet += before;
      sheet += name;
    }
    sheet += "] { float: left }\n";
  }
  Book book;
  const std::uint8_t number = book.Sheet(sheet);
  const std::string name = std::string(60, 'n') + "y";
  EXPECT_EQ(
      Walk(book, {number}, "<" + name + " id='" + name + "' class='" + name + " " + name + "' " + name + "=''/>").lines,
      name + " {float: left}\n");
}

// Rules that each make eight long searches of an element's attributes named `t`,
// with any prefix, all of which match in Searched().
std::string Searches(std::size_t rules, std::string_view after) {
  std::string sheet;
  for (std::size_t rule = 0; rule < rules; ++rule) {
    for (int test = 0; test < 7; ++test) {
      sheet += "[*|t*=" + std::string(100, 'a') + "b]";
    }
    // A selector that no other rule has, so that each has a node of its own.
    sheet += "[*|t^=" + std::string(rule + 1, 'a') + "]";
    sheet += after;
    sheet += '\n';
  }
  return sheet;
}

// An element's attributes that Searches() asks for: two of a's alone, and one
// that ends as the rules ask.
std::string Searched() {
  const std::string as(900, 'a');
  return " t='" + as + "' u:t='" + as + "' v:t='" + as + "b'";
}

TEST(CssCascade, MakesNoMoreTestsOfAnElementsAttributesAfterTheMostWorkTheyMayDo) {
  // The cascade tries the rule written last first, so the tests of the rules
  // written first come after all the searches.
  const std::string first =
      "[*|t] { float: left } * { height: 1px } p { width: 1px } .c { line-height: 1 } "
      "#i { font-size: 2em } p::first-letter { float: right }\n";
  const std::string element = "<p" + Searched() + " class='c' id='i' style='text-indent: 0'/>";
  const std::string document = "<d xmlns:u='u' xmlns:v='v'>" + element + "<p t=''/>" + element + "</d>";
  const auto walk = [&](std::size_t searches) {
    Book book;
    const std::uint8_t number = book.Sheet(first + Searches(searches, " { margin-top: 1em }"));
    EXPECT_TRUE(book.Whole());
    return Walk(book, {number}, document);
  };
  // The fewest searches after which the cascade makes no other test. A walk with
  // one is a little more work than one adds, so the first count tried is less.
  std::size_t searches = CssCascade::kMostTestWork / walk(1).mostWork;
  Walked before;
  Walked after = walk(searches);
  while (after.tooManyTests == 0 && searches < 100) {
    before = after;
    after = walk(++searches);
  }

  // With one fewer, every rule applies, and the reference implementation agrees.
  const std::string last = " p {float: left; width: 1px; height: 1px} first-letter {float: right}\n";
  const std::string all =
      " p {font-size: 2em; line-height: 1; text-indent: 0px; margin-top: 1em; float: left; width: 1px; height: 1px} "
      "first-letter {float: right}\n";
  EXPECT_EQ(before.tooManyTests, 0U);
  EXPECT_TRUE(before.agreed);
  EXPECT_GT(before.mostWork, CssCascade::kMostTestWork * 9 / 10);
  EXPECT_EQ(before.lines, "d {height: 1px}\n" + all + last + all);

  // That counts only the tests of the element's own attributes. Four hundred
  // more selectors, which look for seven elements around a paragraph at each of
  // thirty depths, bring the whole of its work past the most for the tests, and
  // every test is still made.
  std::string around;
  for (int rule = 0; rule < 400; ++rule) {
    around += "x > a > a > a > a > a > a p { margin: 0 }\n";
  }
  Book deep;
  const std::uint8_t deepSheet = deep.Sheet(first + around + Searches(searches - 1, " { margin-top: 1em }"));
  ASSERT_TRUE(deep.Whole());
  std::string nested = "<d xmlns:u='u' xmlns:v='v'>";
  for (int i = 0; i < 30; ++i) {
    nested += "<a>";
  }
  nested += element;
  for (int i = 0; i < 30; ++i) {
    nested += "</a>";
  }
  nested += "</d>";
  const Walked inside = Walk(deep, {deepSheet}, nested);
  EXPECT_GT(inside.mostWork, CssCascade::kMostTestWork);
  EXPECT_EQ(inside.tooManyTests, 0U);
  EXPECT_TRUE(inside.agreed);

  // With that many, the rule whose test comes last does not apply to the two
  // elements that have the long attributes, and applies to the one between
  // them. Every rule that tests no attribute applies to all three.
  const std::string most =
      " p {font-size: 2em; line-height: 1; text-indent: 0px; margin-top: 1em; width: 1px; height: 1px} "
      "first-letter {float: right}\n";
  EXPECT_EQ(after.tooManyTests, 2U);
  EXPECT_EQ(after.lines, "d {height: 1px}\n" + most + last + most);

  // Many times as many cost hardly more: Walk() checks each element's work
  // against MostWorkFor(), and that is little more than the most for the tests.
  const Walked many = walk(300);
  EXPECT_EQ(many.tooManyTests, 2U);
  EXPECT_EQ(many.lines, after.lines);
  EXPECT_GE(many.mostWork, CssCascade::kMostTestWork);
  EXPECT_LT(many.mostWork, CssCascade::kMostTestWork * 11 / 10);
  EXPECT_LT(many.mostAllowed, CssCascade::kMostTestWork * 5 / 4);

  // A test that compares only the last byte of a value reads all of the value to
  // find that byte, and that is work too: these compare 2,400 bytes and read
  // two million.
  std::string ends;
  for (int rule = 0; rule < 100; ++rule) {
    ends += "[*|t$=b][*|t$=b][*|t$=b][*|t$=b][*|t$=b][*|t$=b][*|t$=b][*|t$=b] { margin-top: 1em }\n";
  }
  Book book;
  const std::uint8_t number = book.Sheet(first + ends);
  ASSERT_TRUE(book.Whole());
  const Walked read = Walk(book, {number}, document);
  EXPECT_EQ(read.tooManyTests, 2U);
  EXPECT_EQ(read.lines, after.lines);

  // So is reading an attribute's name, whatever a test asks for.
  std::string names;
  for (int rule = 0; rule < 400; ++rule) {
    names += "[z] { margin-top: 1em }\n";
  }
  Book named;
  const std::uint8_t namedSheet = named.Sheet(names);
  ASSERT_TRUE(named.Whole());
  const std::string longName(3000, 'n');
  EXPECT_EQ(Walk(named, {namedSheet}, "<p " + longName + "='' z=''/>").tooManyTests, 1U);
}

TEST(CssCascade, TestsWhatAnElementIsToOthersOnlyWithTheWorkItsOwnRulesLeave) {
  // Rules for a `q` that each make the searches of an element around it, after
  // two that ask less of that element.
  const std::string sheet = "[*|t] { float: left } d q { width: 1px } [*|t] q { height: 1px }\n";
  const std::string document = "<r xmlns:u='u' xmlns:v='v'><d" + Searched() + "><q/></d></r>";
  Book few;
  const std::uint8_t fewSheet = few.Sheet(sheet + Searches(20, " q { margin-top: 1em }"));
  ASSERT_TRUE(few.Whole());
  const Walked before = Walk(few, {fewSheet}, document);
  EXPECT_EQ(before.tooManyTests, 0U);
  EXPECT_EQ(before.lines, "r\n d {float: left}\n  q {margin-top: 1em; width: 1px; height: 1px}\n");

  // Past the most work, the `d` counts as an element with no attributes for the
  // rules left, and the rule that asks only for its name still applies. The
  // `d` itself loses nothing, because its own rules come first.
  Book many;
  const std::uint8_t manySheet = many.Sheet(sheet + Searches(60, " q { margin-top: 1em }"));
  ASSERT_TRUE(many.Whole());
  const Walked after = Walk(many, {manySheet}, document);
  EXPECT_EQ(after.tooManyTests, 1U);
  EXPECT_EQ(after.lines, "r\n d {float: left}\n  q {margin-top: 1em; width: 1px}\n");
  EXPECT_LT(after.mostWork, CssCascade::kMostTestWork * 11 / 10);

  // So an element's own rules are the same where it is too deep to keep.
  const Walked deep = Walk(many, {manySheet}, document, 0);
  EXPECT_EQ(deep.tooDeep, 3U);
  EXPECT_EQ(deep.tooManyTests, 0U);
  EXPECT_EQ(deep.lines, "r\n d {float: left}\n  q\n");
}

TEST(CssRules, StoresEachNameOnceAndCountsWhatItContains) {
  Book book;
  EXPECT_EQ(book.rules.Bytes(), 2U);
  const std::uint8_t sheet = book.Sheet("p.note { margin-top: 1em }");
  EXPECT_EQ(sheet, 0);
  EXPECT_EQ(book.rules.Sheets(), 1U);
  EXPECT_EQ(book.rules.Rules(), 1U);
  EXPECT_EQ(book.rules.Selectors(), 1U);
  EXPECT_EQ(book.rules.Names(), 2U);
  EXPECT_EQ(book.rules.Nodes(), 0U);
  // Two names, each of 4 bytes, its letters and 2 for where it is; a rule of 3;
  // a selector of 8 and 6 for its part; and a declaration of 4, after the byte
  // that counts the rule's declarations.
  EXPECT_EQ(book.rules.Bytes(), 2U + (4 + 1 + 2) + (4 + 4 + 2) + 3 + (8 + 6) + (1 + 4));

  // The same names again cost nothing: only the rule and its selector.
  const std::size_t before = book.rules.Bytes();
  (void)book.Sheet("p.note { margin-top: 0 }");
  EXPECT_EQ(book.rules.Names(), 2U);
  EXPECT_EQ(book.rules.Bytes(), before + 3 + (8 + 6) + (1 + 2));
  EXPECT_EQ(book.rules.Sheets(), 2U);
  EXPECT_EQ(book.rules.Rules(), 2U);

  // A rule with several selectors stores its declarations once; a number that
  // needs four bytes uses four.
  const std::size_t middle = book.rules.Bytes();
  (void)book.Sheet("p, .note, p.note { text-indent: 99999px; float: left }");
  EXPECT_EQ(book.rules.Selectors(), 5U);
  EXPECT_EQ(book.rules.Bytes(), middle + 3 + (8 + 4) + (8 + 4) + (8 + 6) + (1 + 6 + 3));
}

TEST(CssRules, DoesNotKeepARuleThatSetsNothingOrHasNoSelector) {
  Book book;
  (void)book.Sheet("p { } q { color: red } a:hover { float: left } i { float: left }");
  EXPECT_EQ(book.rules.Rules(), 1U);
  EXPECT_EQ(book.rules.Selectors(), 1U);
  EXPECT_EQ(book.rules.Names(), 1U);
  EXPECT_EQ(book.rules.LeftOutForRoom(), 0U);
  // A `::before` that sets anything but what it generates, and an element
  // that sets what only a `::before` or an `::after` generates.
  Book other;
  (void)other.Sheet("p::before { float: left } p { content: open-quote } q::after { content: close-quote }");
  EXPECT_EQ(other.rules.Rules(), 1U);
  EXPECT_EQ(other.rules.Names(), 1U);
}

TEST(CssRules, LeavesOutAWholeRuleThatDoesNotFitAndKeepsTheRest) {
  // Room for the first rule and not for the second, whose names are long;
  // then for a third that is small.
  Book book(64);
  const std::uint8_t sheet = book.Sheet(
      "p { float: left }\n"
      "p.a-class-with-a-long-name, div.another-of-them > i { width: 1px; float: right }\n"
      "i { width: 2px }");
  EXPECT_EQ(book.rules.Rules(), 2U);
  EXPECT_EQ(book.rules.Selectors(), 2U);
  EXPECT_EQ(book.rules.LeftOutForRoom(), 1U);
  EXPECT_EQ(book.rules.LeftOutForNodes(), 0U);
  EXPECT_EQ(book.rules.Names(), 2U);
  EXPECT_EQ(book.rules.Nodes(), 0U);
  EXPECT_LE(book.rules.Bytes(), 64U);
  EXPECT_FALSE(book.Whole());
  std::vector<std::uint8_t> memory(64);
  CssCascade cascade(book.rules, memory);
  const std::array<std::uint8_t, 1> sheets = {sheet};
  cascade.Begin(sheets);
  const std::array<const char*, 3> classed = {"class", "a-class-with-a-long-name", nullptr};
  CssStyle style;
  CssStyle firstLetter;
  cascade.Open("p", bn::epub::XmlAttributes(classed.data()), style, firstLetter);
  EXPECT_EQ(StyleText(style), "float: left");
  cascade.Open("i", bn::epub::XmlAttributes(nullptr), style, firstLetter);
  EXPECT_EQ(StyleText(style), "width: 2px");

  // With no room at all, or almost none, the table leaves out every rule and
  // nothing else happens.
  for (const std::size_t bytes : {0U, 1U, 2U, 5U, 9U}) {
    Book small(bytes);
    (void)small.Sheet("p { float: left } q { float: right }");
    EXPECT_EQ(small.rules.Rules(), 0U) << bytes;
    EXPECT_EQ(small.rules.LeftOutForRoom(), 2U) << bytes;
    EXPECT_EQ(Walk(small, {0}, "<p/>").lines, "p\n") << bytes;
  }
}

TEST(CssRules, StoresRulesUpToTheLastByteOfItsBlock) {
  // The same sheet in blocks of every size up to what it needs: each table
  // keeps as many of its rules as fit, from the first, and the rules it keeps
  // match the same elements.
  const std::string sheet =
      "p { float: left } div.a > p { width: 1px } h2 + p.b { height: 1px } "
      "#c { text-indent: 0; font-family: \"Courier New\", serif }";
  const std::string_view document = "<div class='a'><h2/><p class='b' id='c'/></div>";
  Book whole;
  const std::uint8_t number = whole.Sheet(sheet);
  const std::size_t needed = whole.rules.Bytes();
  const std::string all = Walk(whole, {number}, document).lines;
  std::uint32_t kept = 0;
  for (std::size_t bytes = 0; bytes <= needed; ++bytes) {
    Book book(bytes);
    (void)book.Sheet(sheet);
    EXPECT_LE(book.rules.Bytes(), std::max<std::size_t>(bytes, 2)) << bytes;
    EXPECT_GE(book.rules.Rules(), kept) << bytes;
    EXPECT_EQ(book.rules.Rules() + book.rules.LeftOutForRoom(), 4U) << bytes;
    kept = book.rules.Rules();
    if (bytes == needed) {
      EXPECT_EQ(kept, 4U);
      EXPECT_EQ(Walk(book, {0}, document).lines, all);
    }
  }
}

TEST(CssRules, DoesNotCountARuleLeftOutIfTheCallerReportsNoSelectorOfIt) {
  // A table with room for no rule at all, which is told of a rule and of none
  // of its selectors, as a caller does that knows that none can match.
  std::vector<std::uint8_t> memory(4);
  CssRules rules(memory);
  std::uint8_t sheet = 0;
  ASSERT_TRUE(rules.BeginSheet(sheet));
  rules.OnRuleBegin();
  rules.OnDeclaration({});
  rules.OnRuleEnd();
  EXPECT_EQ(rules.LeftOutForRoom(), 0U);
  rules.OnRuleBegin();
  std::array<bn::epub::CssCompound, 1> parts;
  parts[0].element = "p";
  bn::epub::CssSelector selector;
  selector.compounds = parts;
  rules.OnSelector(selector);
  rules.OnRuleEnd();
  EXPECT_EQ(rules.LeftOutForRoom(), 1U);
  rules.EndSheet();
  EXPECT_EQ(rules.Rules(), 0U);
}

TEST(CssRules, LeavesOutARuleThatWouldExceedTheNodeLimit) {
  std::string sheet;
  for (std::size_t i = 0; i < CssRules::kMaxNodes; ++i) {
    sheet += "a" + std::to_string(i) + " p { margin-top: " + std::to_string(i) + "px }\n";
  }
  Book book;
  const std::uint8_t number = book.Sheet(sheet + "one-more p, q { float: left }\na7 i, a8 > i { width: 1px }");
  EXPECT_EQ(book.rules.Nodes(), CssRules::kMaxNodes);
  EXPECT_EQ(book.rules.LeftOutForNodes(), 1U);
  EXPECT_EQ(book.rules.LeftOutForRoom(), 0U);
  EXPECT_EQ(book.rules.Rules(), CssRules::kMaxNodes + 1);
  // The table still accepts a rule that needs only nodes that already exist.
  std::vector<std::uint8_t> memory(4096);
  CssCascade cascade(book.rules, memory);
  const std::array<std::uint8_t, 1> sheets = {number};
  cascade.Begin(sheets);
  EXPECT_EQ(cascade.LevelBytes(), 64U);
  const bn::epub::XmlAttributes none(nullptr);
  CssStyle style;
  CssStyle firstLetter;
  cascade.Open("a254", none, style, firstLetter);
  cascade.Open("a8", none, style, firstLetter);
  cascade.Open("p", none, style, firstLetter);
  EXPECT_EQ(StyleText(style), "margin-top: 254px");
  cascade.Close();
  cascade.Open("i", none, style, firstLetter);
  EXPECT_EQ(StyleText(style), "width: 1px");
  cascade.Close();
  cascade.Open("q", none, style, firstLetter);
  EXPECT_EQ(StyleText(style), "");
}

TEST(CssRules, RollsBackToAnEarlierPlace) {
  Book book;
  const std::uint8_t kept = book.Sheet("p { float: left } div p.a { width: 1px } [hidden] { display: none }");
  const std::string_view document = "<div><p class='a'/><p class='b' hidden=''/><i/><q/></div>";
  const std::string before = Walk(book, {kept}, document).lines;
  const CssRules::Place place = book.rules.Here();
  const std::size_t bytes = book.rules.Bytes();
  const std::size_t names = book.rules.Names();
  const std::size_t nodes = book.rules.Nodes();

  // A document's own rules: new names that sort before and after the old ones,
  // more selectors under the old names, new nodes, and a rule that the cascade
  // tries against every element.
  std::uint8_t own = 0;
  ASSERT_TRUE(book.rules.BeginSheet(own));
  CssReader reader;
  bn::core::MemoryByteSource source(
      Bytes("p { float: right } a.b > p.a, zz + p.b { width: 2px } * { height: 1px } "
            "i { font-family: A Face } div p + q { float: none }"));
  EXPECT_EQ(reader.Read(source, book.rules), CssStatus::kOk);
  book.rules.EndSheet();
  EXPECT_EQ(own, 1);
  EXPECT_GT(book.rules.Bytes(), bytes);
  EXPECT_GT(book.rules.Names(), names);
  EXPECT_GT(book.rules.Nodes(), nodes);
  {
    std::vector<std::uint8_t> memory(1024);
    CssCascade cascade(book.rules, memory);
    const std::array<std::uint8_t, 2> sheets = {kept, own};
    cascade.Begin(sheets);
    CssStyle style;
    CssStyle firstLetter;
    cascade.Open("i", bn::epub::XmlAttributes(nullptr), style, firstLetter);
    EXPECT_EQ(StyleText(style), "font-family: {other}; height: 1px");
  }

  book.rules.BackTo(place);
  EXPECT_EQ(book.rules.Bytes(), bytes);
  EXPECT_EQ(book.rules.Names(), names);
  EXPECT_EQ(book.rules.Nodes(), nodes);
  EXPECT_EQ(book.rules.Sheets(), 1U);
  EXPECT_EQ(book.rules.Rules(), 3U);
  EXPECT_EQ(book.rules.Selectors(), 3U);
  // What was there before is unchanged, and agrees with the reference
  // implementation, which never saw the sheet that came and went.
  EXPECT_EQ(Walk(book, {kept, own}, document).lines, before);

  // A small sheet in place of the removed one, which leaves most of what the
  // removed sheet wrote in place: the cascade finds none of it again, neither
  // the rule for every element nor the rules under names that stayed.
  std::uint8_t small = 0xFF;
  ASSERT_TRUE(book.rules.BeginSheet(small));
  bn::core::MemoryByteSource smallSource(Bytes("u { float: none }"));
  EXPECT_EQ(reader.Read(smallSource, book.rules), CssStatus::kOk);
  book.rules.EndSheet();
  EXPECT_EQ(small, own);
  EXPECT_EQ(Walk(book, {kept, small}, "<div><i/><p class='a'/><a class='b'><p class='a'/></a><q/></div>").lines,
            "div\n i\n p {float: left; width: 1px}\n a\n  p {float: left; width: 1px}\n q\n");
  book.rules.BackTo(place);

  // And the table accepts sheets again, from the same number.
  const std::uint8_t again = book.Sheet("q { float: right } div p + q { width: 3px }");
  EXPECT_EQ(again, 1);
  EXPECT_EQ(Walk(book, {kept, again}, "<div><p/><q/></div>").lines,
            "div\n p {float: left}\n q {float: right; width: 3px}\n");

  // BackTo() ignores a place that is no longer valid.
  const CssRules::Place later = book.rules.Here();
  book.rules.BackTo(place);
  const std::size_t now = book.rules.Bytes();
  book.rules.BackTo(later);
  EXPECT_EQ(book.rules.Bytes(), now);
  book.rules.Clear();
  EXPECT_EQ(book.rules.Bytes(), 2U);
  EXPECT_EQ(book.rules.Sheets(), 0U);
  EXPECT_EQ(book.rules.Names(), 0U);
}

TEST(CssRules, AcceptsOneSheetAtATimeUpToTheSheetLimit) {
  std::vector<std::uint8_t> memory(4096);
  CssRules rules(memory);
  std::uint8_t sheet = 0xFF;
  // The table does not keep rules reported outside a sheet.
  CssReader reader;
  bn::core::MemoryByteSource outside(Bytes("p { float: left }"));
  EXPECT_EQ(reader.Read(outside, rules), CssStatus::kOk);
  EXPECT_EQ(rules.Rules(), 0U);
  EXPECT_EQ(rules.Bytes(), 2U);

  ASSERT_TRUE(rules.BeginSheet(sheet));
  EXPECT_EQ(sheet, 0);
  std::uint8_t other = 0xFF;
  EXPECT_FALSE(rules.BeginSheet(other));
  EXPECT_EQ(other, 0xFF);
  // A sheet that ends in the middle of a rule leaves that rule out.
  rules.OnRuleBegin();
  bn::core::MemoryByteSource source(Bytes("p { float: left }"));
  EXPECT_EQ(reader.Read(source, rules), CssStatus::kOk);
  rules.OnRuleBegin();
  rules.EndSheet();
  EXPECT_EQ(rules.Rules(), 1U);
  const std::size_t bytes = rules.Bytes();

  for (std::size_t i = 1; i < CssRules::kMaxSheets; ++i) {
    ASSERT_TRUE(rules.BeginSheet(sheet));
    EXPECT_EQ(sheet, i);
    rules.EndSheet();
  }
  EXPECT_FALSE(rules.BeginSheet(sheet));
  EXPECT_EQ(rules.Sheets(), CssRules::kMaxSheets);
  EXPECT_EQ(rules.Bytes(), bytes);
}

TEST(CssCascade, AgreesWithTheReferenceImplementationOnRandomSheetsAndDocuments) {
  std::mt19937 rng(20261116);  // NOLINT(bugprone-random-generator-seed): the same run every time.
  const auto below = [&rng](std::size_t limit) -> std::size_t { return rng() % limit; };
  const auto one = [&below](std::initializer_list<const char*> of) {
    return std::string(*(of.begin() + below(of.size())));
  };

  const auto part = [&]() {
    std::string text;
    if (below(3) != 0) {
      text += one({"div", "p", "span", "h2", "i", "*"});
    }
    for (std::size_t n = below(5) == 0 ? 2 : below(2); n > 0; --n) {
      text += "." + one({"a", "b", "c"});
    }
    if (below(6) == 0) {
      text += "#" + one({"x", "y"});
    }
    if (below(5) == 0) {
      text += one({"[lang]", "[lang|=en]", "[title~=w]", "[k^=a]", "[k$=b i]", "[*|k*=c]", "[title='']"});
    }
    if (below(8) == 0) {
      text += ":first-child";
    }
    return text.empty() ? std::string("*") : text;
  };
  const auto sheetText = [&]() {
    std::string text;
    for (std::size_t rules = 1 + below(14); rules > 0; --rules) {
      for (std::size_t selectors = 1 + below(3); selectors > 0; --selectors) {
        text += part();
        for (std::size_t more = below(4); more > 0; --more) {
          text += one({" ", " > ", " + ", " ", " + "});
          text += part();
        }
        if (below(8) == 0) {
          text += one({"::first-letter", "::before", ":after", "::after"});
        }
        text += selectors > 1 ? ", " : "";
      }
      text += " {";
      for (std::size_t declarations = 1 + below(4); declarations > 0; --declarations) {
        text += one({"float: left", "float: right", "width: 1px", "width: 2em", "margin: 0 1px", "text-indent: 0",
                     "font-family: A, b", "font-family: serif", "height: 50%", "height: 70000px", "content: open-quote",
                     "content: none", "content: ''", "quotes: none"});
        text += below(7) == 0 ? " !important; " : "; ";
      }
      text += "}\n";
    }
    return text;
  };
  const auto documentText = [&]() {
    std::string text;
    std::vector<std::string> open;
    for (std::size_t elements = 4 + below(40); elements > 0 || !open.empty();) {
      if (elements > 0 && (open.empty() || (open.size() < 7 && below(5) < 3)) && (!open.empty() || text.empty())) {
        const std::string name = one({"div", "p", "span", "h2", "i", "DIV", "q"});
        text += "<" + name;
        if (below(2) == 0) {
          text += " class='" + one({"a", "b", "c", "a b", "c  a", "b c a", ""}) + "'";
        }
        if (below(5) == 0) {
          text += " id='" + one({"x", "y", "z"}) + "'";
        }
        if (below(5) == 0) {
          text += " " + one({"lang='en'", "lang='en-GB'", "title='v w'", "k='ab'", "o:k='xcB'", "title=''"});
        }
        if (below(7) == 0) {
          text += " style='" + one({"float: none", "width: 3px !important", "margin-top: 5px; height: 1px"}) + "'";
        }
        text += '>';
        open.push_back(name);
        --elements;
      } else if (!open.empty()) {
        text += below(4) == 0 ? "words" : "";
        text += "</" + open.back() + ">";
        open.pop_back();
      } else {
        break;
      }
    }
    return text;
  };

  std::size_t elements = 0;
  std::size_t styled = 0;
  std::size_t allSelectors = 0;
  std::size_t chosenSelectors = 0;
  for (int round = 0; round < 400; ++round) {
    Book book;
    std::vector<std::uint8_t> sheets;
    std::vector<std::string> texts;
    for (std::size_t count = 1 + below(3); count > 0; --count) {
      texts.push_back(sheetText());
      sheets.push_back(book.Sheet(texts.back()));
    }
    ASSERT_TRUE(book.Whole());
    // Shuffles the sheets through `below`, so that every standard library puts
    // them in the same order (std::shuffle's order is the library's own).
    for (std::size_t i = sheets.size(); i > 1; --i) {
      const std::size_t j = below(i);
      std::swap(sheets[i - 1], sheets[j]);
    }
    if (below(4) == 0) {
      sheets.pop_back();
    }
    for (int documents = 0; documents < 3; ++documents) {
      // Now and then with room for only a few open elements.
      const std::string document = documentText();
      const Walked walked = Walk(book, sheets, document, below(4) == 0 ? below(6) * 8 : 4096);
      ASSERT_TRUE(walked.agreed) << "round " << round << "\n" << document;
      elements += static_cast<std::size_t>(std::count(walked.lines.begin(), walked.lines.end(), '\n'));
      styled += static_cast<std::size_t>(std::count(walked.lines.begin(), walked.lines.end(), '{'));

      // A table of only the selectors that the document's names may match sets
      // the same for every element.
      std::vector<std::uint8_t> nameMemory(bn::epub::DocumentNames::kBytes);
      bn::epub::DocumentNames names(nameMemory);
      names.Clear();
      std::vector<std::uint8_t> parserMemory(65536);
      bn::epub::XmlParser parser(parserMemory);
      bn::core::MemoryByteSource source(Bytes(document));
      ASSERT_EQ(parser.Parse(source, names), bn::epub::XmlStatus::kOk);
      Book chosen;
      for (const std::string& text : texts) {
        chosen.SheetFor(text, names);
      }
      ASSERT_TRUE(Walk(chosen, sheets, document).agreed) << "round " << round << "\n" << document;
      allSelectors += book.rules.Selectors();
      chosenSelectors += chosen.rules.Selectors();
    }
  }
  // Some selectors were of no use to their document, and most were of some.
  EXPECT_LT(chosenSelectors * 10, allSelectors * 9);
  EXPECT_GT(chosenSelectors * 10, allSelectors * 2);
  // The test was not empty: there were elements, and rules that matched a good
  // share of them.
  EXPECT_GT(elements, 10000U);
  EXPECT_GT(styled * 3, elements);
}

}  // namespace
