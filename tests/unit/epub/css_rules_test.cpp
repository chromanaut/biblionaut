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
#include "style_text.h"

namespace {

using bn::epub::CssCascade;
using bn::epub::CssProperty;
using bn::epub::CssReader;
using bn::epub::CssRules;
using bn::epub::CssStatus;
using bn::epub::CssStyle;
using bn::epub::CssValue;
using bn::test::NumberText;

std::span<const std::uint8_t> Bytes(std::string_view text) {
  // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): characters, as the bytes they are.
  return {reinterpret_cast<const std::uint8_t*>(text.data()), text.size()};
}

// Returns what a style sets, as "property: value; property: value", in the order
// of CssProperty.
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
      text = NumberText(value.number) + bn::epub::CssUnitName(value.unit);
    } else {
      // The family class, and the names if there are any. A value from a cascade
      // has none.
      text = "{" + std::string(bn::epub::CssFamilyClassName(value.familyClass)) + "}" + std::string(value.families);
    }
    out += (out.empty() ? "" : "; ") + std::string(bn::epub::CssPropertyName(property)) + ": " + text;
  }
  return out;
}

// A table of rules and the reference implementation, with the same sheets.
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

  // Adds a sheet to both, but gives the table only the selectors that can match
  // in the document that `names` describes.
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

  // Returns whether the table holds every rule. Only then must it agree with the
  // reference implementation.
  bool Whole() const { return rules.LeftOutForRoom() == 0 && rules.LeftOutForNodes() == 0; }

 private:
  std::vector<std::uint8_t> memory_;

 public:
  CssRules rules;
  bn::test::CssReference reference;
};

// The result of a walk through a document.
struct Walked {
  // A line for each element: one space for each element around it, its name, its
  // values in braces, and "first-letter" with the values for its first letter.
  // The braces and "first-letter" are missing if there are no values.
  std::string lines;
  std::uint32_t tooDeep = 0;
  std::uint32_t tooManyClasses = 0;
  std::uint32_t tooManyTests = 0;
  std::uint64_t mostWork = 0;
  std::uint64_t mostAllowed = 0;  // The highest MostWorkFor() of any element.
  std::uint64_t mostLooks = 0;    // The highest MostWorkFor() without the work for bytes.
  std::size_t levelBytes = 0;
  bool agreed = true;  // Whether the reference implementation agreed on every element that the test compared.
};

// Walks through `document` with a cascade and the reference implementation,
// which both use the sheets in `sheets`.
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
      // The reference implementation has every rule and makes every attribute
      // test. So the two can differ if the table left out a rule, or once the
      // cascade has skipped a test. A skipped test can also affect later
      // elements, whose rules may depend on this one.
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
  // An element must meet every condition of the selector's last part.
  EXPECT_EQ(Styles("p.a.b#x { float: left }",
                   "<d><p class='a b' id='x'/><p class='b a c' id='x'/><p class='a' id='x'/><p class='a b'/>"
                   "<q class='a b' id='x'/><p class='a b' id='y'/></d>"),
            "d\n p {float: left}\n p {float: left}\n p\n p\n q\n p\n");
  EXPECT_EQ(Styles("", "<a><b/></a>"), "a\n b\n");
  EXPECT_EQ(Styles("p { margin: 0 }", "<a><b/></a>"), "a\n b\n");
}

TEST(CssCascade, MatchesAnElementsNameInAnyCaseAndItsClassesAndIdExactly) {
  EXPECT_EQ(Styles("P { float: left } .Note { float: right } #Top { width: 1px }",
                   "<d><P/><p/><p class='note'/><p class='Note'/><i id='top'/><i id='Top'/></d>"),
            "d\n P {float: left}\n p {float: left}\n p {float: left}\n p {float: right}\n i\n i {width: 1px}\n");
}

TEST(CssCascade, LetsTheSelectorWithHigherSpecificityWin) {
  // An ID wins over a class, and a class over an element's name, in any order of
  // the rules.
  EXPECT_EQ(Styles("#x { float: left } .a { float: right } p { float: none }",
                   "<d><p class='a' id='x'/><p class='a'/><p/></d>"),
            "d\n p {float: left}\n p {float: right}\n p {float: none}\n");
  // More conditions of one kind win over fewer. An attribute test counts as a
  // class.
  EXPECT_EQ(Styles("p.a.b { width: 2px } p.a { width: 1px } div p { height: 2px } p { height: 1px } "
                   "p[lang] { text-indent: 2px } p.a { text-indent: 1px } p { text-indent: 0 }",
                   "<div><p class='a b' lang='en'/></div>"),
            "div\n p {text-indent: 1px; width: 2px; height: 2px}\n");
  // One condition of a higher kind wins over any number of a lower kind: a class
  // over eight element names, and an ID over as many classes as a selector can
  // have. Each `:link` counts as a class, but all of them need only one
  // attribute test, so a selector can have many.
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
  // Within a rule, the last declaration wins, unless an earlier one is important.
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
  // The same for the element's own `style`, which wins over the rule.
  EXPECT_EQ(Styles("p { font-family: Georgia }",
                   "<d><p style='font-family: \"Letter Gothic\", serif'/><p style=\"font: 1em 'Gill Sans'\"/></d>"),
            "d\n"
            " p {font-family: {mono}}\n"
            " p {font-style: normal; font-weight: normal; font-variant: normal; font-family: {sans}; font-size: 1em; "
            "line-height: normal; font-variant-numeric: normal}\n");
}

TEST(CssCascade, ReturnsTheMarkerTypeOfAListItem) {
  // Each declaration sets the type with `list-style-type` or `list-style`, in a
  // rule or in the element's own `style`.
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

TEST(CssRules, StoresOnlyTheClassAndFirstFamilyKey) {
  Book shortName;
  (void)shortName.Sheet("p { font-family: x }");
  Book longNames;
  (void)longNames.Sheet(
      "p { font-family: \"A Face With A Very Long Name Indeed\", \"And Another After It\", Georgia, "
      "'Times New Roman', serif }");
  EXPECT_EQ(longNames.rules.Bytes(), shortName.rules.Bytes());
  EXPECT_EQ(longNames.rules.Names(), 1U) << "the element's name, and no family's";
  // A generic family needs as much memory as a keyword. A named family also
  // needs four bytes for its key.
  Book generic;
  (void)generic.Sheet("p { font-family: serif }");
  Book word;
  (void)word.Sheet("p { font-style: italic }");
  EXPECT_EQ(generic.rules.Bytes(), word.rules.Bytes());
  EXPECT_EQ(shortName.rules.Bytes(), word.rules.Bytes() + 4);
  EXPECT_EQ(bn::epub::CssFamilyKey("SERIF"), 0U);
  EXPECT_EQ(bn::epub::CssFamilyKey("'DejaVu Sans', Arial"), bn::epub::CssFamilyKey("dejavu sans"));
}

TEST(CssCascade, MatchesASelectorAgainstAnElementsAncestors) {
  EXPECT_EQ(Styles("div p { float: left } div > p { width: 1px } section div i { height: 1px }",
                   "<section><p/><div><p><i/></p><q><p/></q></div></section>"),
            "section\n p\n div\n  p {float: left; width: 1px}\n   i {height: 1px}\n  q\n   p {float: left}\n");
  // The nearest match for an ancestor is not always the right one. Here the
  // nearest `b` is not a child of an `a`, and an outer `b` is.
  EXPECT_EQ(Styles("a > b c { float: left } a > b > c d { width: 1px }",
                   "<a><b><x><b><c><y><c><d/></c></y></c></b></x></b></a>"),
            "a\n b\n  x\n   b\n    c {float: left}\n     y\n      c {float: left}\n       d\n");
  EXPECT_EQ(Styles("a > b > c d { width: 1px }", "<a><b><c><b><c><d/></c></b></c></b></a>"),
            "a\n b\n  c\n   b\n    c\n     d {width: 1px}\n");
  // The outermost element has no ancestor.
  EXPECT_EQ(Styles("a a { float: left } a > a { width: 1px } * > a { height: 1px }", "<a><a/></a>"),
            "a\n a {float: left; width: 1px; height: 1px}\n");
}

TEST(CssCascade, MatchesASelectorAgainstAnElementsPrecedingSiblings) {
  // Only the previous sibling counts, with or without text before the element.
  // The parent, and an element inside a sibling, do not.
  EXPECT_EQ(Styles("h2 + p { text-indent: 0 }",
                   "<d><h2/><p/><p/><h2/>text<p/><h2><p/></h2><q><h2/></q><p/><h2/><i/><p/></d>"),
            "d\n h2\n p {text-indent: 0px}\n p\n h2\n p {text-indent: 0px}\n h2\n  p\n q\n  h2\n p\n h2\n i\n p\n");
  // A chain of siblings.
  EXPECT_EQ(Styles("hgroup > h2 + p + p + p + p { float: left } h2 + p + p { width: 1px } p + p { height: 1px }",
                   "<hgroup><h2/><p/><p/><p/><p/><p/></hgroup>"),
            "hgroup\n h2\n p\n p {width: 1px; height: 1px}\n p {height: 1px}\n p {float: left; height: 1px}\n"
            " p {height: 1px}\n");
  // The sibling can also be an ancestor's. The outermost element has no sibling.
  EXPECT_EQ(Styles("tr + tr td { float: left } i + tr > td + td { width: 1px } * + table { height: 1px }",
                   "<table><tr><td/></tr><tr><td/><td/></tr><i/><tr><td/><td/></tr></table>"),
            "table\n tr\n  td\n tr\n  td {float: left}\n  td {float: left}\n i\n tr\n  td\n  td {width: 1px}\n");
}

TEST(CssCascade, MatchesFirstChildOnAnElementThatNoneComesBeforeInItsParent) {
  // Text before the element does not count. The outermost element is also a
  // first child.
  EXPECT_EQ(Styles("p:first-child { float: left } :first-child { width: 1px }",
                   "<d>text<p><i/><i/></p><p><q><p/></q></p><q/><p/></d>"),
            "d {width: 1px}\n p {float: left; width: 1px}\n  i {width: 1px}\n  i\n p\n  q {width: 1px}\n"
            "   p {float: left; width: 1px}\n q\n p\n");
  // `:first-child` in other parts of a selector, and with other conditions.
  EXPECT_EQ(Styles("tr:first-child td { float: left } td:first-child + td { width: 1px } "
                   "p.a:first-child, p.b:first-child { height: 1px }",
                   "<d><tr><td/><td/><td/></tr><tr><td/><td/></tr><q><p class='a'/><p class='b'/></q></d>"),
            "d\n tr\n  td {float: left}\n  td {float: left; width: 1px}\n  td {float: left}\n tr\n  td\n"
            "  td {width: 1px}\n q\n  p {height: 1px}\n  p\n");
  // Books style the first paragraph of a chapter in this way.
  EXPECT_EQ(Styles("div p:first-child { text-indent: 0 } div p { text-indent: 1em }", "<div><p/><p/></div>"),
            "div\n p {text-indent: 0px}\n p {text-indent: 1em}\n");
}

TEST(CssCascade, AppliesEachAttributeTestOfASelector) {
  const std::string document =
      "<d><p/><p a=''/><p a='x'/><p a='x y'/><p a='y x-z'/><p a='x-z'/><p a='xz'/><p a='zx'/><p a='X'/></d>";
  const auto which = [&document](std::string_view selector) {
    // A character for each of the nine `p` elements: `x` if the selector matches.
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
  // An `i` after the value ignores case.
  EXPECT_EQ(which("[a=x i]"), "..x.....x");
  EXPECT_EQ(which("[a~=X i]"), "..xx....x");
  EXPECT_EQ(which("[a*=Z i]"), "....xxxx.");
  // Every attribute test of a selector must pass.
  EXPECT_EQ(which("[a^=x][a$=z]"), ".....xx..");
  EXPECT_EQ(which("[a][b]"), ".........");
}

TEST(CssCascade, AppliesALinkRuleOnlyToAnElementWithAnHref) {
  // A link, a link's target, which has no `href`, and a link with an empty
  // `href`.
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
  // A rule for a `::before` or an `::after` sets only `content`, and a rule for
  // the element sets everything else, even if both are in one rule.
  EXPECT_EQ(Styles("q::before { content: none; font-size: 2em } q::after { content: close-quote } "
                   "q { content: open-quote; quotes: none } p:before, i { content: no-open-quote; font-style: italic }",
                   "<p><q/><i/></p>"),
            "p {::before content: no-open-quote}\n"
            " q {quotes: none; ::before content: none; ::after content: close-quote}\n"
            " i {font-style: italic}\n");
  // `content` follows the same order of precedence as other properties.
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
  // The later sheet in the list wins, in any order of the sheets in the table,
  // unless the earlier sheet's selector has a higher specificity.
  EXPECT_EQ(Walk(book, {first, second, third}, document).lines,
            "div\n p {text-indent: 0px; float: none; width: 1px; height: 1px}\n");
  EXPECT_EQ(Walk(book, {third, second, first}, document).lines,
            "div\n p {text-indent: 0px; float: left; width: 1px; height: 1px}\n");
  EXPECT_EQ(Walk(book, {third, first}, document).lines, "div\n p {text-indent: 0px; float: left; width: 1px}\n");
  // A sheet that is twice in the list counts at its last position. The cascade
  // skips an unknown number.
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
  // The cascade tries the selectors of a class only once, even if the element
  // has the class several times.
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
  // No selector has a condition on other elements, so the cascade needs no
  // memory for open elements.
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

  // All the selectors together use two nodes: "div" and "p".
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
  // With room for two open elements, the cascade keeps no record of an element
  // at the third level. It still tests that element against the two around it,
  // but tests the children of that element only on their own conditions.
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
  // With room for one, it cannot record the elements at the second level, so a
  // condition on a previous sibling fails there.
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
  // An extra Close() has no effect.
  cascade.Close();
  cascade.Close();
  cascade.Close();
  EXPECT_EQ(cascade.Depth(), 0U);
}

TEST(CssCascade, DoesNoMoreWorkForAnElementThanMostWorkForAllows) {
  // Forty selectors for a `p`. The outermost part of each has eight attribute
  // tests and is a separate node, so the cascade tests every element against
  // forty such nodes. Each selector also needs six nested `a` elements, which
  // the cascade looks for at every depth.
  std::string sheet;
  for (int i = 0; i < 40; ++i) {
    sheet += "[z][z][z][z][z][z][z][w" + std::to_string(i) + "] > a > a > a > a > a > a p { margin: 0 }\n";
  }
  Book book;
  const std::uint8_t number = book.Sheet(sheet);
  ASSERT_TRUE(book.Whole());
  EXPECT_EQ(book.rules.Nodes(), 41U);
  // A `p` inside thirty `a` elements. Only the last of its thirty attributes has
  // the tested name, so each test reads all of them.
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
  // The document must need at least half of the bound, or the bound would be too
  // loose to be useful. This compares with the bound without the bytes, because
  // the tests compare few bytes here.
  EXPECT_LE(walked.mostWork, walked.mostAllowed);
  EXPECT_GT(walked.mostWork * 2, walked.mostLooks);
}

TEST(CssCascade, ComparesNoMoreBytesOfAnElementThanMostWorkForAllows) {
  // Each rule searches eight times for 111 a's and a `b` in every attribute
  // named `t`, with any prefix. The element has three such attributes. Two have
  // only a's before a final `c`, so the search nearly matches at every place,
  // and the third matches at its end.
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
    // For values about as long as the searched text, the element needs more than
    // a third of the bound.
    const Walked close = Walk(book, {number}, document(130));
    EXPECT_EQ(close.lines, "d\n p {float: left}\n");
    EXPECT_GT(close.mostWork * 3, close.mostAllowed);
    // Values nine times as long need less than nine times the work.
    const Walked wide = Walk(book, {number}, document(1170));
    EXPECT_EQ(wide.lines, "d\n p {float: left}\n");
    EXPECT_LT(wide.mostWork, close.mostWork * 9);
    EXPECT_EQ(wide.tooManyTests, 0U);
  }
  // The other tests, also on values of several words that nearly match.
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
  // Names that differ only in the last letter: of elements, IDs, classes, and
  // attributes.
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

// Returns rules that each make seven long searches in the attributes named `t`,
// with any prefix. All of them match in Searched().
std::string Searches(std::size_t rules, std::string_view after) {
  std::string sheet;
  for (std::size_t rule = 0; rule < rules; ++rule) {
    for (int test = 0; test < 7; ++test) {
      sheet += "[*|t*=" + std::string(100, 'a') + "b]";
    }
    // This test differs in each rule, so that each rule needs its own node.
    sheet += "[*|t^=" + std::string(rule + 1, 'a') + "]";
    sheet += after;
    sheet += '\n';
  }
  return sheet;
}

// Returns the attributes that Searches() tests: two with only a's, and one that
// ends with the `b` of the searched text.
std::string Searched() {
  const std::string as(900, 'a');
  return " t='" + as + "' u:t='" + as + "' v:t='" + as + "b'";
}

TEST(CssCascade, MakesNoMoreTestsOfAnElementsAttributesAfterTheMostWorkTheyMayDo) {
  // The cascade tries the newest rule first, so it tests these rules after all
  // the searches.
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
  // Finds the fewest searches that use up kMostTestWork. walk(1) also does other
  // work, so the first count is too low.
  std::size_t searches = CssCascade::kMostTestWork / walk(1).mostWork;
  Walked before;
  Walked after = walk(searches);
  while (after.tooManyTests == 0 && searches < 100) {
    before = after;
    after = walk(++searches);
  }

  // With one search fewer, every rule applies.
  const std::string last = " p {float: left; width: 1px; height: 1px} first-letter {float: right}\n";
  const std::string all =
      " p {font-size: 2em; line-height: 1; text-indent: 0px; margin-top: 1em; float: left; width: 1px; height: 1px} "
      "first-letter {float: right}\n";
  EXPECT_EQ(before.tooManyTests, 0U);
  EXPECT_TRUE(before.agreed);
  EXPECT_GT(before.mostWork, CssCascade::kMostTestWork * 9 / 10);
  EXPECT_EQ(before.lines, "d {height: 1px}\n" + all + last + all);

  // Only attribute tests count toward kMostTestWork. Here four hundred more
  // selectors look for seven ancestors at each of thirty depths. They bring the
  // total work above kMostTestWork, and the cascade still makes every test.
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

  // With that many searches, the rule `[*|t]` comes too late for the two
  // elements with the long attributes, but applies to the element between them.
  // The rules without attribute tests apply to all three.
  const std::string most =
      " p {font-size: 2em; line-height: 1; text-indent: 0px; margin-top: 1em; width: 1px; height: 1px} "
      "first-letter {float: right}\n";
  EXPECT_EQ(after.tooManyTests, 2U);
  EXPECT_EQ(after.lines, "d {height: 1px}\n" + most + last + most);

  // Many more searches cost little more, because the cascade stops them.
  // Walk() checks the work of each element against MostWorkFor().
  const Walked many = walk(300);
  EXPECT_EQ(many.tooManyTests, 2U);
  EXPECT_EQ(many.lines, after.lines);
  EXPECT_GE(many.mostWork, CssCascade::kMostTestWork);
  EXPECT_LT(many.mostWork, CssCascade::kMostTestWork * 11 / 10);
  EXPECT_LT(many.mostAllowed, CssCascade::kMostTestWork * 5 / 4);

  // `$=` compares only the last byte of a value, but reads all of the value to
  // find its end. Reading counts as work too, and these tests read far more
  // bytes than they compare.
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

  // Reading the name of an attribute also counts.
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
  // The rules style a `q`, and each makes the searches on an ancestor of it. Two
  // earlier rules need less work.
  const std::string sheet = "[*|t] { float: left } d q { width: 1px } [*|t] q { height: 1px }\n";
  const std::string document = "<r xmlns:u='u' xmlns:v='v'><d" + Searched() + "><q/></d></r>";
  Book few;
  const std::uint8_t fewSheet = few.Sheet(sheet + Searches(20, " q { margin-top: 1em }"));
  ASSERT_TRUE(few.Whole());
  const Walked before = Walk(few, {fewSheet}, document);
  EXPECT_EQ(before.tooManyTests, 0U);
  EXPECT_EQ(before.lines, "r\n d {float: left}\n  q {margin-top: 1em; width: 1px; height: 1px}\n");

  // After the tests of the `d` have used the budget, the remaining nodes with
  // an attribute test fail. The node that tests only its name still matches. The
  // `d` keeps its own values, because the cascade tries the selectors before the
  // nodes.
  Book many;
  const std::uint8_t manySheet = many.Sheet(sheet + Searches(60, " q { margin-top: 1em }"));
  ASSERT_TRUE(many.Whole());
  const Walked after = Walk(many, {manySheet}, document);
  EXPECT_EQ(after.tooManyTests, 1U);
  EXPECT_EQ(after.lines, "r\n d {float: left}\n  q {margin-top: 1em; width: 1px}\n");
  EXPECT_LT(after.mostWork, CssCascade::kMostTestWork * 11 / 10);

  // The values of the `d` are the same if it is too deep to keep.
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
  // Each of the two names has 4 bytes, its letters, and 2 bytes for its offset.
  // The rule has 3 bytes, its selector 8 and 6 for the compound, and its
  // declaration 4 after a byte for the count.
  EXPECT_EQ(book.rules.Bytes(), 2U + (4 + 1 + 2) + (4 + 4 + 2) + 3 + (8 + 6) + (1 + 4));

  // The second sheet adds only a rule and a selector, because the names exist.
  const std::size_t before = book.rules.Bytes();
  (void)book.Sheet("p.note { margin-top: 0 }");
  EXPECT_EQ(book.rules.Names(), 2U);
  EXPECT_EQ(book.rules.Bytes(), before + 3 + (8 + 6) + (1 + 2));
  EXPECT_EQ(book.rules.Sheets(), 2U);
  EXPECT_EQ(book.rules.Rules(), 2U);

  // The selectors of a rule share its declarations. The large number needs four
  // bytes.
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
  // A rule for a `::before` can set only `content`, and a rule for an element
  // cannot set it.
  Book other;
  (void)other.Sheet("p::before { float: left } p { content: open-quote } q::after { content: close-quote }");
  EXPECT_EQ(other.rules.Rules(), 1U);
  EXPECT_EQ(other.rules.Names(), 1U);
}

TEST(CssRules, LeavesOutAWholeRuleThatDoesNotFitAndKeepsTheRest) {
  // The table has room for the first and the third rule, but not for the long
  // names of the second.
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

  // A table with almost no room leaves out every rule.
  for (const std::size_t bytes : {0U, 1U, 2U, 5U, 9U}) {
    Book small(bytes);
    (void)small.Sheet("p { float: left } q { float: right }");
    EXPECT_EQ(small.rules.Rules(), 0U) << bytes;
    EXPECT_EQ(small.rules.LeftOutForRoom(), 2U) << bytes;
    EXPECT_EQ(Walk(small, {0}, "<p/>").lines, "p\n") << bytes;
  }
}

TEST(CssRules, StoresRulesUpToTheLastByteOfItsBlock) {
  // Tries every size of block up to the size that the sheet needs.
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
  // The table has no room for a rule. The caller reports a rule without any
  // selector, as DocumentSheets does if it knows that none can match.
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
  // The last rule in the sheet needs only existing nodes, so the table kept it.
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

  // This sheet adds names before and after the old ones in name order, selectors
  // under old names, nodes, and a selector for every element.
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
  // The older rules are unchanged. The reference implementation never had the
  // removed sheet.
  EXPECT_EQ(Walk(book, {kept, own}, document).lines, before);

  // A small sheet overwrites only the start of the removed one. The cascade must
  // not find what remains of it: the selector for every element, and the
  // selectors under names that stayed.
  std::uint8_t small = 0xFF;
  ASSERT_TRUE(book.rules.BeginSheet(small));
  bn::core::MemoryByteSource smallSource(Bytes("u { float: none }"));
  EXPECT_EQ(reader.Read(smallSource, book.rules), CssStatus::kOk);
  book.rules.EndSheet();
  EXPECT_EQ(small, own);
  EXPECT_EQ(Walk(book, {kept, small}, "<div><i/><p class='a'/><a class='b'><p class='a'/></a><q/></div>").lines,
            "div\n i\n p {float: left; width: 1px}\n a\n  p {float: left; width: 1px}\n q\n");
  book.rules.BackTo(place);

  // A new sheet gets the number of the removed one.
  const std::uint8_t again = book.Sheet("q { float: right } div p + q { width: 3px }");
  EXPECT_EQ(again, 1);
  EXPECT_EQ(Walk(book, {kept, again}, "<div><p/><q/></div>").lines,
            "div\n p {float: left}\n q {float: right; width: 3px}\n");

  // BackTo() ignores a Place beyond the end of the table.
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
  // The table ignores rules outside a sheet.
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
  // EndSheet() discards an unfinished rule.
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
    // Does not use std::shuffle(), whose order differs between standard
    // libraries.
    for (std::size_t i = sheets.size(); i > 1; --i) {
      const std::size_t j = below(i);
      std::swap(sheets[i - 1], sheets[j]);
    }
    if (below(4) == 0) {
      sheets.pop_back();
    }
    for (int documents = 0; documents < 3; ++documents) {
      // Some of the walks have room for only a few open elements.
      const std::string document = documentText();
      const Walked walked = Walk(book, sheets, document, below(4) == 0 ? below(6) * 8 : 4096);
      ASSERT_TRUE(walked.agreed) << "round " << round << "\n" << document;
      elements += static_cast<std::size_t>(std::count(walked.lines.begin(), walked.lines.end(), '\n'));
      styled += static_cast<std::size_t>(std::count(walked.lines.begin(), walked.lines.end(), '{'));

      // A table with only the selectors that can match in the document must give
      // every element the same values.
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
  // The choice must remove a good share of the selectors, but not nearly all.
  EXPECT_LT(chosenSelectors * 10, allSelectors * 9);
  EXPECT_GT(chosenSelectors * 10, allSelectors * 2);
  // The random documents must have enough elements, and the rules must match
  // many of them.
  EXPECT_GT(elements, 10000U);
  EXPECT_GT(styled * 3, elements);
}

}  // namespace
