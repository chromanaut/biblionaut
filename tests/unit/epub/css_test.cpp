#include "epub/css.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <random>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "core/byte_source.h"
#include "source_fakes.h"
#include "style_text.h"

namespace {

using bn::epub::CssAttributeTest;
using bn::epub::CssCombinator;
using bn::epub::CssDropped;
using bn::epub::CssReader;
using bn::epub::CssStatus;
using bn::epub::CssValue;
using bn::test::NumberText;
using bn::test::PieceSource;

// Records everything that a CssReader reports, a line each:
//
//   {                  a rule begins
//   S a,b,c selector   a selector, after its counts of ids, classes and elements
//   D property: value  a declaration of the rule
//   }                  the rule ends
//   I url              an @import
//   X kind: text       something skipped
class Recorder final : public bn::epub::CssHandler {
 public:
  void OnRuleBegin() noexcept override {
    lines += "{\n";
    outOfOrder = outOfOrder || inRule;
    inRule = true;
    declared = false;
    ++begun;
  }
  void OnSelector(const bn::epub::CssSelector& selector) noexcept override {
    // Selectors come inside a rule, before its declarations.
    outOfOrder = outOfOrder || !inRule || declared;
    std::string text;
    for (const bn::epub::CssCompound& part : selector.compounds) {
      text += part.combinator == CssCombinator::kDescendant ? " "
              : part.combinator == CssCombinator::kChild    ? " > "
              : part.combinator == CssCombinator::kAdjacent ? " + "
                                                            : "";
      if (part.element.empty() && part.id.empty() && part.classes.empty() && part.attributes.empty() &&
          !part.firstChild) {
        text += '*';
      }
      text += part.element;
      if (!part.id.empty()) {
        text += "#" + std::string(part.id);
      }
      for (const std::string_view name : part.classes) {
        text += "." + std::string(name);
      }
      // An attribute test: [name], or [name="value"] with the operator that
      // compares the value with the attribute's.
      for (const bn::epub::CssAttribute& attribute : part.attributes) {
        text += std::string("[") + (attribute.anyPrefix ? "*|" : "") + std::string(attribute.name);
        if (attribute.test != CssAttributeTest::kPresent) {
          text += std::string(bn::epub::CssAttributeTestName(attribute.test)) + "\"" + std::string(attribute.value) +
                  "\"" + (attribute.anyCase ? " i" : "");
        }
        text += ']';
      }
      text += part.firstChild ? ":first-child" : "";
    }
    if (selector.pseudoElement != bn::epub::CssPseudoElement::kNone) {
      text += std::string(" ") + bn::epub::CssPseudoElementName(selector.pseudoElement);
    }
    const std::uint32_t rank = selector.specificity;
    lines += "S " + std::to_string(rank >> 16U) + "," + std::to_string((rank >> 8U) & 0xFFU) + "," +
             std::to_string(rank & 0xFFU) + " " + text + "\n";
    ++selectors;
  }
  void OnDeclaration(const bn::epub::CssDeclaration& declaration) noexcept override {
    declared = true;
    std::string value;
    if (declaration.value.kind == CssValue::Kind::kKeyword) {
      value = bn::epub::CssKeywordName(declaration.value.keyword);
    } else if (declaration.value.kind == CssValue::Kind::kLength) {
      value = NumberText(declaration.value.number) + bn::epub::CssUnitName(declaration.value.unit);
    } else {
      std::array<char, 64> name{};
      std::string_view rest = declaration.value.families;
      for (std::string_view one = bn::epub::CssNextFamily(rest, name); !one.empty();
           one = bn::epub::CssNextFamily(rest, name)) {
        value += (value.empty() ? "" : ", ") + std::string(one);
      }
    }
    lines += std::string("D ") + bn::epub::CssPropertyName(declaration.property) + ": " + value +
             (declaration.important ? " !important" : "") + "\n";
  }
  void OnRuleEnd() noexcept override {
    lines += "}\n";
    outOfOrder = outOfOrder || !inRule;
    inRule = false;
    ++ended;
  }
  bool OnFontFaceBegin() noexcept override {
    if (!faces) {
      return false;
    }
    lines += "F {\n";
    return true;
  }
  void OnFontDescriptor(std::string_view name, std::string_view value) noexcept override {
    lines += std::string(name) + "=" + std::string(value) + "\n";
  }
  void OnFontFaceEnd() noexcept override { lines += "F }\n"; }
  void OnImport(std::string_view url) noexcept override {
    lines += "I " + std::string(url) + "\n";
    outOfOrder = outOfOrder || inRule;
  }
  void OnDropped(CssDropped dropped, std::string_view text) noexcept override {
    lines += std::string("X ") + bn::epub::CssDroppedName(dropped) + ": " + std::string(text.substr(0, 60)) + "\n";
  }

  std::string lines;
  int selectors = 0;
  std::uint32_t begun = 0;  // Rules begun, and rules ended.
  std::uint32_t ended = 0;
  bool inRule = false;
  bool faces = false;
  bool declared = false;    // The current rule has declared something.
  bool outOfOrder = false;  // Something was reported at a time when it cannot be.
};

// Returns what a CssReader reports for `sheet`, read `pieceBytes` at a time.
std::string Read(std::string_view sheet, std::size_t pieceBytes = 4096) {
  PieceSource source(sheet, pieceBytes);
  Recorder recorder;
  CssReader reader;
  EXPECT_EQ(reader.Read(source, recorder), CssStatus::kOk);
  EXPECT_TRUE(reader.Finished());
  return recorder.lines;
}

// Returns what a CssReader reports for one declaration, in a rule by itself.
std::string Declared(std::string_view declaration) {
  const std::string lines = Read("a{" + std::string(declaration) + "}");
  const std::string_view begin = "{\nS 0,0,1 a\n";
  const std::string_view end = "}\n";
  EXPECT_TRUE(lines.starts_with(begin) && lines.ends_with(end)) << lines;
  return lines.substr(begin.size(), lines.size() - begin.size() - end.size());
}

TEST(CssReader, FontDescriptorsAreOptInAndNeverEnterTheCascade) {
  constexpr std::string_view kSheet = "@font-face { font-family: 'F'; src: url(../F.ttf); } p { font-style: italic }";
  const auto ordinary = Read("p { font-style: italic }");
  EXPECT_EQ(Read(kSheet, 1), "X at-rule: font-face\n" + ordinary);
  PieceSource source(kSheet, 1);
  CssReader reader;
  Recorder recorder;
  recorder.faces = true;
  EXPECT_EQ(reader.Read(source, recorder), CssStatus::kOk);
  EXPECT_EQ(recorder.lines, "F {\nfont-family='F'\nsrc=url(../F.ttf)\nF }\n" + ordinary);
  EXPECT_EQ(reader.Rules(), 1U);
  EXPECT_EQ(reader.Declarations(), 1U);
}

TEST(CssReader, ReportsIncompleteFontDescriptorsEvenWhenTheSheetEndsInsideTheRule) {
  const std::string sheet = "@FONT-FACE{ broken;src:" + std::string(CssReader::kMaxDeclaration, 'x');
  PieceSource source(sheet, 3);
  CssReader reader;
  Recorder recorder;
  recorder.faces = true;
  EXPECT_EQ(reader.Read(source, recorder), CssStatus::kOk);
  EXPECT_TRUE(recorder.lines.starts_with("F {\n=\n=\nX "));
  EXPECT_TRUE(recorder.lines.ends_with("\nF }\n"));
  EXPECT_EQ(reader.Dropped(CssDropped::kTooLong), 1U);
}

TEST(CssReader, ReportsARulesSelectorsAndDeclarations) {
  EXPECT_EQ(Read("p.first, h1 { text-indent: 0; font-weight: bold }\n.note { margin-left: 2em; }"),
            "{\n"
            "S 0,1,1 p.first\n"
            "S 0,0,1 h1\n"
            "D text-indent: 0px\n"
            "D font-weight: bold\n"
            "}\n"
            "{\n"
            "S 0,1,0 .note\n"
            "D margin-left: 2em\n"
            "}\n");
  EXPECT_EQ(Read(""), "");
  EXPECT_EQ(Read("   \n\t "), "");
  EXPECT_EQ(Read("p{}"), "{\nS 0,0,1 p\n}\n");
}

TEST(CssReader, ReadsTypeClassAndIdSelectorsJoinedByDescendantOrChildCombinators) {
  struct Checker final : bn::epub::CssHandler {
    void OnRuleBegin() noexcept override {}
    void OnSelector(const bn::epub::CssSelector& selector) noexcept override {
      ASSERT_EQ(selector.compounds.size(), 4U);
      EXPECT_EQ(selector.compounds[0].combinator, CssCombinator::kFirst);
      EXPECT_EQ(selector.compounds[0].element, "div");
      EXPECT_EQ(selector.compounds[0].id, "main");
      EXPECT_TRUE(selector.compounds[0].classes.empty());
      EXPECT_EQ(selector.compounds[1].combinator, CssCombinator::kDescendant);
      EXPECT_EQ(selector.compounds[1].element, "");
      ASSERT_EQ(selector.compounds[1].classes.size(), 2U);
      EXPECT_EQ(selector.compounds[1].classes[0], "a");
      EXPECT_EQ(selector.compounds[1].classes[1], "b");
      EXPECT_EQ(selector.compounds[2].combinator, CssCombinator::kChild);
      EXPECT_EQ(selector.compounds[2].element, "p");
      EXPECT_EQ(selector.compounds[3].combinator, CssCombinator::kChild);
      EXPECT_EQ(selector.compounds[3].element, "");
      EXPECT_EQ(selector.compounds[3].id, "");
      EXPECT_TRUE(selector.compounds[3].classes.empty());
      EXPECT_EQ(selector.pseudoElement, bn::epub::CssPseudoElement::kNone);
      EXPECT_EQ(selector.specificity, (1U << 16U) | (2U << 8U) | 2U);
      ++seen;
    }
    void OnDeclaration(const bn::epub::CssDeclaration& /*declaration*/) noexcept override {}
    void OnRuleEnd() noexcept override {}
    void OnImport(std::string_view /*url*/) noexcept override {}
    void OnDropped(CssDropped /*dropped*/, std::string_view /*text*/) noexcept override {}
    int seen = 0;
  };
  Checker checker;
  bn::core::MemoryByteSource source({reinterpret_cast<const std::uint8_t*>("div#main .a.b>p  >  * {}"), 24});
  CssReader reader;
  EXPECT_EQ(reader.Read(source, checker), CssStatus::kOk);
  EXPECT_EQ(checker.seen, 1);

  // Spaces and line ends around the parts make no difference.
  EXPECT_EQ(Read("\n div\t#main\n>p.x { }"), "{\nS 1,1,2 div #main > p.x\n}\n");
}

TEST(CssReader, ReadsTheNextSiblingCombinator) {
  EXPECT_EQ(Read("h2 + p, h1+p.first, div > h2 + p i, a+b+c {}"),
            "{\nS 0,0,2 h2 + p\nS 0,1,2 h1 + p.first\nS 0,0,4 div > h2 + p i\nS 0,0,3 a + b + c\n}\n");
  // A `+` that is part of a number, or of anything in brackets, is not a
  // combinator.
  EXPECT_EQ(Read("li:nth-child(2n+1), [title=\"a+b\"] {}"),
            "X pseudo-class: :nth-child\n{\nS 0,1,0 [title=\"a+b\"]\n}\n");
  // The combinator joins two parts, and needs both.
  for (const char* bad : {"+ p", "p +", "p + + q", "p + > q", "p > + q"}) {
    EXPECT_EQ(Read(std::string(bad) + " , b {}"), "X selector: " + std::string(bad) + "\n{\nS 0,0,1 b\n}\n") << bad;
  }
}

TEST(CssReader, ReadsTheAttributeTestsOfASelector) {
  struct Checker final : bn::epub::CssHandler {
    void OnRuleBegin() noexcept override {}
    void OnSelector(const bn::epub::CssSelector& selector) noexcept override {
      ASSERT_EQ(selector.compounds.size(), 2U);
      const bn::epub::CssCompound& section = selector.compounds[0];
      EXPECT_EQ(section.element, "section");
      ASSERT_EQ(section.attributes.size(), 2U);
      EXPECT_EQ(section.attributes[0].name, "epub:type");
      EXPECT_EQ(section.attributes[0].test, CssAttributeTest::kWord);
      EXPECT_EQ(section.attributes[0].value, "chapter");
      EXPECT_FALSE(section.attributes[0].anyCase);
      EXPECT_FALSE(section.attributes[0].anyPrefix);
      EXPECT_EQ(section.attributes[1].name, "hidden");
      EXPECT_EQ(section.attributes[1].test, CssAttributeTest::kPresent);
      EXPECT_EQ(section.attributes[1].value, "");
      const bn::epub::CssCompound& last = selector.compounds[1];
      EXPECT_EQ(last.combinator, CssCombinator::kChild);
      EXPECT_EQ(last.element, "");
      EXPECT_TRUE(last.classes.empty());
      ASSERT_EQ(last.attributes.size(), 1U);
      EXPECT_EQ(last.attributes[0].name, "lang");
      EXPECT_EQ(last.attributes[0].test, CssAttributeTest::kDash);
      EXPECT_EQ(last.attributes[0].value, "EN");
      EXPECT_TRUE(last.attributes[0].anyCase);
      EXPECT_TRUE(last.attributes[0].anyPrefix);
      // Each attribute test counts as a class does.
      EXPECT_EQ(selector.specificity, (3U << 8U) | 1U);
      ++seen;
    }
    void OnDeclaration(const bn::epub::CssDeclaration& /*declaration*/) noexcept override {}
    void OnRuleEnd() noexcept override {}
    void OnImport(std::string_view /*url*/) noexcept override {}
    void OnDropped(CssDropped /*dropped*/, std::string_view /*text*/) noexcept override {}
    int seen = 0;
  };
  Checker checker;
  const std::string_view sheet = "section[epub|type~=\"chapter\"][hidden] > [*|lang|=EN i] {}";
  // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): characters, as the bytes they are.
  bn::core::MemoryByteSource source({reinterpret_cast<const std::uint8_t*>(sheet.data()), sheet.size()});
  CssReader reader;
  EXPECT_EQ(reader.Read(source, checker), CssStatus::kOk);
  EXPECT_EQ(checker.seen, 1);

  // Every way of comparing a value with an attribute's, with the value in
  // either kind of quotes or as an identifier, and spaces wherever they are
  // allowed.
  EXPECT_EQ(Read("[a], [a=b], [a~='b'], [a|=\"b\"], [a^=b], [a$=b], [a*=b], [ a = b ], [a='b'i], [a=b S] {}"),
            "{\nS 0,1,0 [a]\nS 0,1,0 [a=\"b\"]\nS 0,1,0 [a~=\"b\"]\nS 0,1,0 [a|=\"b\"]\nS 0,1,0 [a^=\"b\"]\n"
            "S 0,1,0 [a$=\"b\"]\nS 0,1,0 [a*=\"b\"]\nS 0,1,0 [a=\"b\"]\nS 0,1,0 [a=\"b\" i]\nS 0,1,0 [a=\"b\"]\n}\n");
  // Together with the rest of a part, in any order; and a value may be empty.
  EXPECT_EQ(Read("a.x[href]#y[rel=\"\"]:link, td[colspan=\"2\"] p {}"),
            "{\nS 1,4,1 a#y.x[href][rel=\"\"][href]\nS 0,1,2 td[colspan=\"2\"] p\n}\n");
}

TEST(CssReader, ReportsAnAttributesNameAsADocumentWritesIt) {
  // In lowercase, with a `:` after a namespace's prefix. `|` with no prefix
  // means no namespace, which is the namespace of a plain name; `*|` means any.
  EXPECT_EQ(Read("[EPUB|Type~=\"Note\"], [xml|lang], [|title], [*|HREF], [DATA-x=A] {}"),
            "{\nS 0,1,0 [epub:type~=\"Note\"]\nS 0,1,0 [xml:lang]\nS 0,1,0 [title]\nS 0,1,0 [*|href]\n"
            "S 0,1,0 [data-x=\"A\"]\n}\n");
  // CssReader distinguishes a prefix from the operator that begins with the
  // same character.
  EXPECT_EQ(Read("[a|b|=c], [a|=c], [*|a|=c] {}"),
            "{\nS 0,1,0 [a:b|=\"c\"]\nS 0,1,0 [a|=\"c\"]\nS 0,1,0 [*|a|=\"c\"]\n}\n");
  // CssReader removes the backslashes from both halves before it joins them.
  EXPECT_EQ(Read(R"([\65 pub|t\79pe], [e\70 ub\:type] {})"), "{\nS 0,1,0 [epub:type]\nS 0,1,0 [epub:type]\n}\n");
}

TEST(CssReader, RemovesTheQuotesAndBackslashesFromAnAttributesValue) {
  // Either kind of quotes, with the other kind inside kept as it is; a quote, a
  // character by its number and a line end after a backslash; and anything else
  // inside quotes stands for itself.
  EXPECT_EQ(Read(R"([a="x y"], [a='say "hi"'], [a="say \"hi\""], [a='\41 b\63'], [a="1\
2"], [a=\31 0], [a="]{,;"] {})"),
            "{\nS 0,1,0 [a=\"x y\"]\nS 0,1,0 [a=\"say \"hi\"\"]\nS 0,1,0 [a=\"say \"hi\"\"]\n"
            "S 0,1,0 [a=\"Abc\"]\nS 0,1,0 [a=\"12\"]\nS 0,1,0 [a=\"10\"]\nS 0,1,0 [a=\"]{,;\"]\n}\n");
}

TEST(CssReader, DropsBracketsThatDoNotContainAnAttributeTest) {
  for (const char* bad :
       {"[]",     "[ ]",  "[a=]", "[a=1]",   "[=b]",   "[a b]", "[a=b c]", "[a=b ii]", "[a=b i i]",  "[a==b]", "[a~b]",
        "[a!=b]", "[1a]", "[a|]", "[a|b|c]", "[|a|b]", "[*|]",  "[*a]",    "[a='b'x]", "[a='b''c']", "p[a][]"}) {
    EXPECT_EQ(Read(std::string(bad) + " , b {}"), "X attribute selector: " + std::string(bad) + "\n{\nS 0,0,1 b\n}\n")
        << bad;
  }
  // CssReader reports what it drops as the sheet wrote it, with the name not
  // yet lowercased or joined.
  EXPECT_EQ(Read("[Epub|TYPE=\"x\" y], i {}"), "X attribute selector: [Epub|TYPE=\"x\" y]\n{\nS 0,0,1 i\n}\n");
  // Brackets that are not closed consume the rest of the list, because a
  // comma inside brackets does not separate two selectors.
  EXPECT_EQ(Read("[a , b {} i {}"), "X attribute selector: [a , b\nX rule: \n{\nS 0,0,1 i\n}\n");
  EXPECT_EQ(Read("p[a=b, b {} i {}"), "X attribute selector: p[a=b, b\nX rule: \n{\nS 0,0,1 i\n}\n");
  // A string that is not closed ends with its line, and is then not a value,
  // whether or not a quote comes later. Neither is a string that the text ends
  // in the middle of, after a backslash.
  EXPECT_EQ(Read("[a=\"b\n], b {} i {}"), "X attribute selector: [a=\"b\n], b\nX rule: \n{\nS 0,0,1 i\n}\n");
  EXPECT_EQ(Read("[a=\"b\nc\"]\n, i {}"), "X attribute selector: [a=\"b\nc\"]\n{\nS 0,0,1 i\n}\n");
  EXPECT_EQ(Read("[a=\"b\\ \n{} i {}"), "X attribute selector: [a=\"b\\\nX rule: \n{\nS 0,0,1 i\n}\n");
}

TEST(CssReader, LowercasesElementNamesAndLeavesClassesAndIdsAsTheyAre) {
  EXPECT_EQ(Read("DIV.Note P#Top{}"), "{\nS 1,1,2 div.Note p#Top\n}\n");
}

TEST(CssReader, DecodesBackslashEscapesInNames) {
  // A backslash before a character that could not otherwise be in a name;
  // and a character by its number, with the space that ends the number.
  EXPECT_EQ(Read(R"(.a\:b, .\31 0, #x\2e y, .caf\e9, .\1F600 z {})"),
            "{\nS 0,1,0 .a:b\nS 0,1,0 .10\nS 1,0,0 #x.y\nS 0,1,0 .caf\xC3\xA9\nS 0,1,0 .\xF0\x9F\x98\x80z\n}\n");
  // A number that is not a character becomes the replacement character, or a
  // `?` where the escape is shorter than the replacement character's bytes and
  // there is no room for them.
  EXPECT_EQ(Read(R"(.\0z, .x\0, .\0\0 y {})"), "{\nS 0,1,0 .?z\nS 0,1,0 .x?\nS 0,1,0 .?\xEF\xBF\xBDy\n}\n");
  EXPECT_EQ(Read(R"(.\0 a, .\D800 b, .\110000 c {})"),
            "{\nS 0,1,0 .\xEF\xBF\xBD"
            "a\nS 0,1,0 .\xEF\xBF\xBD"
            "b\nS 0,1,0 .\xEF\xBF\xBD"
            "c\n}\n");
}

TEST(CssReader, ReadsLinkAsATestThatTheElementHasAnHref) {
  // With or without the element's name, and once however often it is written.
  EXPECT_EQ(Read("a:link, a.ref:LINK, :link, .x:link, *:link, a:link:link, div :link > i {}"),
            "{\nS 0,1,1 a[href]\nS 0,2,1 a.ref[href]\nS 0,1,0 [href]\nS 0,2,0 .x[href]\nS 0,1,0 [href]\n"
            "S 0,2,1 a[href]\nS 0,1,2 div [href] > i\n}\n");
  // It needs room for its test of the attribute.
  EXPECT_EQ(Read("a[a][b][c][d][e][f][g][h]:link, a[a][b][c][d][e][f][g]:link {}"),
            "X selector: a[a][b][c][d][e][f][g][h]:link\n{\nS 0,8,1 a[a][b][c][d][e][f][g][href]\n}\n");
}

TEST(CssReader, ReadsFirstChildAsAConditionThatCountsAsAClass) {
  EXPECT_EQ(Read("p:first-child, div.x > P:FIRST-CHILD, :first-child, *:first-child + p, p:first-child.a#b[c], "
                 "a:link:first-child, p:first-child::first-letter {}"),
            "{\nS 0,1,1 p:first-child\nS 0,2,2 div.x > p:first-child\nS 0,1,0 :first-child\n"
            "S 0,1,1 :first-child + p\nS 1,3,1 p#b.a[c]:first-child\nS 0,2,1 a[href]:first-child\n"
            "S 0,1,2 p:first-child ::first-letter\n}\n");
  // Written twice, it is one condition that counts twice.
  EXPECT_EQ(Read("p:first-child:first-child {}"), "{\nS 0,2,1 p:first-child\n}\n");
  // It takes nothing in brackets, it is no pseudo-element, and the other
  // conditions on an element's place among its siblings are not read.
  EXPECT_EQ(Read("p:first-child(1), p::first-child, p:last-child, p:first-of-type, p:not(:first-child), q {}"),
            "X pseudo-class: :first-child\nX pseudo-element: ::first-child\nX pseudo-class: :last-child\n"
            "X pseudo-class: :first-of-type\nX pseudo-class: :not\n{\nS 0,0,1 q\n}\n");
}

TEST(CssReader, ReadsFirstLetter) {
  EXPECT_EQ(Read("p::first-letter, p.x:first-letter {}"),
            "{\nS 0,0,2 p ::first-letter\nS 0,1,2 p.x ::first-letter\n}\n");
  // Nothing can come after it, in its own part of the selector or in
  // another.
  EXPECT_EQ(Read("p::first-letter span {}"), "X selector: p::first-letter span\nX rule: \n");
  EXPECT_EQ(
      Read("p::first-letter::first-letter, p::first-letter.x, p:first-letter:link, p::first-letter[x] {}"),
      "X selector: p::first-letter::first-letter\nX selector: p::first-letter.x\nX selector: p:first-letter:link\n"
      "X selector: p::first-letter[x]\nX rule: \n");
}

TEST(CssReader, ReadsBeforeAndAfter) {
  EXPECT_EQ(Read("q::before, q.x:after, p::BEFORE {}"),
            "{\nS 0,0,2 q ::before\nS 0,1,2 q.x ::after\nS 0,0,2 p ::before\n}\n");
  // Nothing can come after them, in their own part of the selector or in
  // another.
  EXPECT_EQ(Read("q::before span, q::after::before, q::before.x {}"),
            "X selector: q::before span\nX selector: q::after::before\nX selector: q::before.x\nX rule: \n");
}

TEST(CssReader, DropsASelectorItDoesNotSupportAndKeepsTheRulesOtherSelectors) {
  EXPECT_EQ(Read("h1 ~ p, p[lang=], a:hover, p::first-line, li:nth-child(2n + 1), h2 ~ p, q:first-line, p { "
                 "margin-top: 0 }"),
            "X sibling selector: h1 ~ p\n"
            "X attribute selector: p[lang=]\n"
            "X pseudo-class: :hover\n"
            "X pseudo-element: ::first-line\n"
            "X pseudo-class: :nth-child\n"
            "X sibling selector: h2 ~ p\n"
            "X pseudo-element: :first-line\n"
            "{\n"
            "S 0,0,1 p\n"
            "D margin-top: 0px\n"
            "}\n");
  // A comma inside brackets is not between two selectors.
  EXPECT_EQ(Read("p:not(.a, .b), [title=\"a,b\"] x, i {}"),
            "X pseudo-class: :not\n{\nS 0,1,1 [title=\"a,b\"] x\nS 0,0,1 i\n}\n");
  // Text that is not a selector at all.
  for (const char* bad :
       {"> p", "p >", "p > > q", "p..a", ".5a", "#", "p#a#b", "svg|rect", "p*", "*p", "p$", "1a", ""}) {
    EXPECT_EQ(Read(std::string(bad) + " , b {}"), "X selector: " + std::string(bad) + "\n{\nS 0,0,1 b\n}\n") << bad;
  }
}

TEST(CssReader, DropsARuleThatHasNoSelectorsLeft) {
  PieceSource source("p ~ p, a:visited { margin: 0; color: red } b { font-style: italic }", 4096);
  Recorder recorder;
  CssReader reader;
  EXPECT_EQ(reader.Read(source, recorder), CssStatus::kOk);
  // CssReader neither reports nor counts the rule's declarations.
  EXPECT_EQ(recorder.lines,
            "X sibling selector: p ~ p\nX pseudo-class: :visited\nX rule: \n{\nS 0,0,1 b\nD font-style: italic\n}\n");
  EXPECT_EQ(reader.Rules(), 1U);
  EXPECT_EQ(reader.Declarations(), 1U);
  EXPECT_EQ(reader.Dropped(CssDropped::kRule), 1U);
  EXPECT_EQ(reader.Dropped(CssDropped::kProperty), 0U);
}

TEST(CssReader, DropsASelectorThatExceedsTheLimitOfPartsClassesOrAttributeTests) {
  std::string parts = "a";
  for (std::size_t i = 1; i < CssReader::kMaxCompounds; ++i) {
    parts += " > a";
  }
  EXPECT_EQ(Read(parts + "{}"), "{\nS 0,0,8 " + parts + "\n}\n");
  EXPECT_EQ(Read(parts + " b, i {}"), "X selector: " + (parts + " b").substr(0, 60) + "\n{\nS 0,0,1 i\n}\n");

  std::string classes = "p";
  for (std::size_t i = 0; i < CssReader::kMaxClasses; ++i) {
    classes += ".c";
  }
  EXPECT_EQ(Read(classes + "{}"), "{\nS 0,12,1 " + classes + "\n}\n");
  EXPECT_EQ(Read(classes + ".d, i {}"), "X selector: " + classes + ".d\n{\nS 0,0,1 i\n}\n");

  // CssReader counts attribute tests over the whole selector, as it counts
  // classes.
  std::string attributes = "p";
  for (std::size_t i = 0; i < CssReader::kMaxAttributes; ++i) {
    attributes += i % 2 == 0 ? "[a]" : " q[b]";
  }
  EXPECT_EQ(Read(attributes + "{}"), "{\nS 0,8,5 " + attributes + "\n}\n");
  EXPECT_EQ(Read(attributes + "[c], i {}"), "X selector: " + attributes + "[c]\n{\nS 0,0,1 i\n}\n");
}

TEST(CssReader, ReadsEachPropertyItSupports) {
  const std::vector<std::pair<const char*, const char*>> cases = {
      {"font-style: italic", "D font-style: italic\n"},
      {"font-style: oblique", "D font-style: oblique\n"},
      {"font-weight: bold", "D font-weight: bold\n"},
      {"font-weight: 600", "D font-weight: 600\n"},
      {"font-weight: lighter", "D font-weight: lighter\n"},
      // A value of `font-variant` sets figures back to normal, as CSS
      // specifies.
      {"font-variant: small-caps", "D font-variant: small-caps\nD font-variant-numeric: normal\n"},
      {"font-variant: inherit", "D font-variant: inherit\nD font-variant-numeric: inherit\n"},
      // Of the keywords for figures, CssReader keeps only old-style figures.
      {"font-variant-numeric: oldstyle-nums", "D font-variant-numeric: oldstyle-nums\n"},
      {"font-variant-numeric: Tabular-Nums  OLDSTYLE-NUMS slashed-zero", "D font-variant-numeric: oldstyle-nums\n"},
      {"font-variant-numeric: tabular-nums", "D font-variant-numeric: normal\n"},
      {"font-variant-numeric: lining-nums ordinal diagonal-fractions", "D font-variant-numeric: normal\n"},
      {"font-variant-numeric: normal", "D font-variant-numeric: normal\n"},
      {"font-variant-numeric: unset", "D font-variant-numeric: inherit\n"},
      {"font-family: Georgia, \"Times New Roman\" , serif", "D font-family: georgia, times new roman, serif\n"},
      {"font-size: 1.25em", "D font-size: 1.25em\n"},
      {"font-size: x-small", "D font-size: x-small\n"},
      {"font-size: larger", "D font-size: larger\n"},
      {"font-size: 90%", "D font-size: 90%\n"},
      {"line-height: 1.4", "D line-height: 1.4\n"},
      {"line-height: 120%", "D line-height: 120%\n"},
      {"line-height: normal", "D line-height: normal\n"},
      {"text-align: justify", "D text-align: justify\n"},
      {"text-align: start", "D text-align: start\n"},
      {"text-indent: -1.5em", "D text-indent: -1.5em\n"},
      {"text-decoration: line-through", "D text-decoration: line-through\n"},
      {"text-decoration: none", "D text-decoration: none\n"},
      {"text-decoration: underline dotted red", "D text-decoration: underline\n"},
      {"text-decoration-line: overline", "D text-decoration: overline\n"},
      {"vertical-align: super", "D vertical-align: super\n"},
      {"vertical-align: -0.25em", "D vertical-align: -0.25em\n"},
      {"vertical-align: text-bottom", "D vertical-align: text-bottom\n"},
      {"margin-top: auto", "D margin-top: auto\n"},
      {"margin-right: -2px", "D margin-right: -2px\n"},
      {"margin-bottom: 5%", "D margin-bottom: 5%\n"},
      {"margin-left: 1rem", "D margin-left: 1rem\n"},
      {"padding-top: 0", "D padding-top: 0px\n"},
      {"padding-right: .5em", "D padding-right: 0.5em\n"},
      {"padding-bottom: 3px", "D padding-bottom: 3px\n"},
      {"padding-left: 10%", "D padding-left: 10%\n"},
      {"display: none", "D display: none\n"},
      {"display: inline-block", "D display: inline-block\n"},
      {"display: list-item", "D display: list-item\n"},
      {"float: left", "D float: left\n"},
      {"float: none", "D float: none\n"},
      {"page-break-before: always", "D break-before: always\n"},
      {"page-break-before: right", "D break-before: always\n"},
      {"page-break-after: avoid", "D break-after: avoid\n"},
      {"page-break-inside: avoid", "D break-inside: avoid\n"},
      {"break-before: page", "D break-before: always\n"},
      {"break-after: auto", "D break-after: auto\n"},
      {"break-inside: avoid-page", "D break-inside: avoid\n"},
      {"width: 50%", "D width: 50%\n"},
      {"height: auto", "D height: auto\n"},
      {"list-style-type: none", "D list-style-type: none\n"},
      {"list-style-type: disc", "D list-style-type: disc\n"},
      {"list-style-type: circle", "D list-style-type: circle\n"},
      {"list-style-type: square", "D list-style-type: square\n"},
      {"list-style-type: decimal", "D list-style-type: decimal\n"},
      {"list-style-type: decimal-leading-zero", "D list-style-type: decimal-leading-zero\n"},
      {"list-style-type: lower-alpha", "D list-style-type: lower-alpha\n"},
      {"list-style-type: upper-alpha", "D list-style-type: upper-alpha\n"},
      {"list-style-type: lower-roman", "D list-style-type: lower-roman\n"},
      {"list-style-type: upper-roman", "D list-style-type: upper-roman\n"},
      // The Latin alphabet by its other name.
      {"list-style-type: lower-latin", "D list-style-type: lower-alpha\n"},
      {"list-style-type: Upper-Latin", "D list-style-type: upper-alpha\n"},
      {"list-style-type: inherit", "D list-style-type: inherit\n"},
      // In capitals, and with space around the colon.
      {"FONT-STYLE :\tITALIC", "D font-style: italic\n"},
      {"Margin-Left:2EM", "D margin-left: 2em\n"},
      // The keywords that every property accepts.
      {"font-size: inherit", "D font-size: inherit\n"},
      {"display: initial", "D display: initial\n"},
      {"text-align: unset", "D text-align: inherit\n"},
      // What a `::before` or an `::after` generates, and the marks of quotes.
      {"content: open-quote", "D content: open-quote\n"},
      {"content: Close-Quote", "D content: close-quote\n"},
      {"content: no-open-quote", "D content: no-open-quote\n"},
      {"content: no-close-quote", "D content: no-close-quote\n"},
      {"content: none", "D content: none\n"},
      {"content: normal", "D content: normal\n"},
      {"content: inherit", "D content: inherit\n"},
      // An empty string generates nothing, as `none` does.
      {"content: \"\"", "D content: none\n"},
      {"content: ''", "D content: none\n"},
      {"quotes: none", "D quotes: none\n"},
      {"quotes: auto", "D quotes: auto\n"},
      {"quotes: initial", "D quotes: initial\n"},
      // How white space is laid out.
      {"white-space: normal", "D white-space: normal\n"},
      {"white-space: nowrap", "D white-space: nowrap\n"},
      {"white-space: pre", "D white-space: pre\n"},
      {"white-space: Pre-Wrap", "D white-space: pre-wrap\n"},
      {"white-space: pre-line", "D white-space: pre-line\n"},
      {"white-space: break-spaces", "D white-space: break-spaces\n"},
      {"white-space: inherit", "D white-space: inherit\n"},
      // How an element is placed, and how far `position: relative` moves it.
      {"position: static", "D position: static\n"},
      {"position: Relative", "D position: relative\n"},
      {"position: absolute", "D position: absolute\n"},
      {"position: fixed", "D position: fixed\n"},
      {"position: sticky", "D position: sticky\n"},
      {"position: initial", "D position: initial\n"},
      {"top: -0.5em", "D top: -0.5em\n"},
      {"top: auto", "D top: auto\n"},
      {"top: 10%", "D top: 10%\n"},
      {"bottom: -0.25em", "D bottom: -0.25em\n"},
      {"bottom: 1px", "D bottom: 1px\n"},
      {"bottom: inherit", "D bottom: inherit\n"},
      // How letters are cased. The values that change the width of
      // characters are dropped.
      {"text-transform: none", "D text-transform: none\n"},
      {"text-transform: Uppercase", "D text-transform: uppercase\n"},
      {"text-transform: lowercase", "D text-transform: lowercase\n"},
      {"text-transform: capitalize", "D text-transform: capitalize\n"},
      {"text-transform: inherit", "D text-transform: inherit\n"},
      {"text-transform: full-width", "X value: text-transform: full-width\n"},
      {"text-transform: uppercase full-width", "X value: text-transform: uppercase full-width\n"},
      {"letter-spacing: 0.12em", "D letter-spacing: 0.12em\n"},
      {"letter-spacing: -1px", "D letter-spacing: -1px\n"},
      {"letter-spacing: 0", "D letter-spacing: 0px\n"},
      {"letter-spacing: Normal", "D letter-spacing: normal\n"},
      {"letter-spacing: inherit", "D letter-spacing: inherit\n"},
      {"letter-spacing: 10%", "X value: letter-spacing: 10%\n"},
      {"letter-spacing: 2", "X value: letter-spacing: 2\n"},
      {"letter-spacing: 0.3 em", "X value: letter-spacing: 0.3 em\n"},
      {"letter-spacing: auto", "X value: letter-spacing: auto\n"},
      // Whether an element's text and pictures are shown.
      {"visibility: visible", "D visibility: visible\n"},
      {"visibility: Hidden", "D visibility: hidden\n"},
      {"visibility: collapse", "D visibility: collapse\n"},
      {"visibility: inherit", "D visibility: inherit\n"},
      {"visibility: unset", "D visibility: inherit\n"},
      {"visibility: initial", "D visibility: initial\n"},
      {"visibility: none", "X value: visibility: none\n"},
      {"visibility: hidden visible", "X value: visibility: hidden visible\n"},
      {"opacity: inherit", "D opacity: inherit\n"},
      {"opacity: initial", "D opacity: initial\n"},
      {"opacity: unset", "D opacity: inherit\n"},
  };
  for (const auto& [declaration, lines] : cases) {
    EXPECT_EQ(Declared(declaration), lines) << declaration;
  }
}

TEST(CssReader, ReportsAnOpacityAsZeroOrOne) {
  for (const char* zero : {"0", "0.0", ".0", "+0", "-0", "00", "000.000", "0%", "0.00%", "0e3", "0E-3", "0.0e+12",
                           "-0.0e0%", "-1", "-0.5", "-20%", "-.001", "-1e-9", "0e99999999999999999999"}) {
    EXPECT_EQ(Declared("opacity: " + std::string(zero)), "D opacity: 0\n") << zero;
  }
  // The smallest number above zero is still not zero.
  for (const char* more : {"1", "1.0", "0.5", ".5", "+.5", "50%", "100%", "2", "1e2", "1E-2", "0.01", "0.0001", "00.10",
                           "0.00000000000000000000000000000001", "1e-300", "0.1e-99999999999999999999", "0.004%",
                           "99999999999999999999999999"}) {
    EXPECT_EQ(Declared("opacity: " + std::string(more)), "D opacity: 1\n") << more;
  }
  for (const char* bad : {"0px",     "0em",         "1.",   "0.",    ".",           "+",   "-",        "-.",      "%",
                          "e3",      ".e3",         "0e",   "0e+",   "0e-",         "0e%", "0 %",      "- 0",     "--0",
                          "+-0",     "0.0.0",       "0..0", "0e1.5", "0%%",         "0 0", "0,5",      "0/1",     "0x0",
                          "calc(0)", "calc(1 - 1)", "none", "auto",  "transparent", "NaN", "infinity", "var(--o)"}) {
    EXPECT_EQ(Declared("opacity: " + std::string(bad)), "X value: opacity: " + std::string(bad) + "\n") << bad;
  }
  EXPECT_EQ(Declared("opacity: 0 !important"), "D opacity: 0 !important\n");
}

TEST(CssReader, ExpandsMarginAndPaddingIntoTheFourSides) {
  EXPECT_EQ(Declared("margin: 1em"),
            "D margin-top: 1em\nD margin-right: 1em\nD margin-bottom: 1em\nD margin-left: 1em\n");
  EXPECT_EQ(Declared("margin: 1em auto"),
            "D margin-top: 1em\nD margin-right: auto\nD margin-bottom: 1em\nD margin-left: auto\n");
  EXPECT_EQ(Declared("margin: 1px 2px 3px"),
            "D margin-top: 1px\nD margin-right: 2px\nD margin-bottom: 3px\nD margin-left: 2px\n");
  EXPECT_EQ(Declared("padding: 1px 2px 3px 4px"),
            "D padding-top: 1px\nD padding-right: 2px\nD padding-bottom: 3px\nD padding-left: 4px\n");
  EXPECT_EQ(Declared("margin: inherit"),
            "D margin-top: inherit\nD margin-right: inherit\nD margin-bottom: inherit\nD margin-left: inherit\n");
  // CssReader reads all of the value or none of it.
  EXPECT_EQ(Declared("margin: 1px 2px 3px 4px 5px"), "X value: margin: 1px 2px 3px 4px 5px\n");
  EXPECT_EQ(Declared("margin: 1px red"), "X value: margin: 1px red\n");
  EXPECT_EQ(Declared("margin: 1px inherit"), "X value: margin: 1px inherit\n");
  EXPECT_EQ(Declared("padding: 1px -2px"), "X value: padding: 1px -2px\n");
  EXPECT_EQ(Declared("padding: auto"), "X value: padding: auto\n");
  EXPECT_EQ(Declared("margin:"), "X value: margin:\n");
  // Generated text other than a quote, and marks that a book lists itself.
  EXPECT_EQ(Declared("content: \"(\""), "X value: content: \"(\"\n");
  EXPECT_EQ(Declared("content: open-quote \"x\""), "X value: content: open-quote \"x\"\n");
  EXPECT_EQ(Declared("content: attr(title)"), "X value: content: attr(title)\n");
  EXPECT_EQ(Declared("quotes: \"<\" \">\""), "X value: quotes: \"<\" \">\"\n");
  // A browser's own name for a value, and the two-part form of CSS Text 4.
  EXPECT_EQ(Declared("white-space: -moz-pre-wrap"), "X value: white-space: -moz-pre-wrap\n");
  EXPECT_EQ(Declared("white-space: collapse wrap"), "X value: white-space: collapse wrap\n");
  EXPECT_EQ(Declared("position: -webkit-sticky"), "X value: position: -webkit-sticky\n");
  EXPECT_EQ(Declared("top: 1px 2px"), "X value: top: 1px 2px\n");
  EXPECT_EQ(Declared("bottom: none"), "X value: bottom: none\n");
  EXPECT_EQ(Declared("left: -999em"), "D left: -999em\n");
  EXPECT_EQ(Declared("left: auto"), "D left: auto\n");
  EXPECT_EQ(Declared("left: none"), "X value: left: none\n");
}

TEST(CssReader, KeepsOnlyTheMarkerTypeOfListStyle) {
  EXPECT_EQ(Declared("list-style: none"), "D list-style-type: none\n");
  EXPECT_EQ(Declared("list-style: square"), "D list-style-type: square\n");
  // CssReader skips the marker's position and its picture, in any order.
  EXPECT_EQ(Declared("list-style: lower-roman inside"), "D list-style-type: lower-roman\n");
  EXPECT_EQ(Declared("list-style: OUTSIDE url(dot.png) Decimal"), "D list-style-type: decimal\n");
  EXPECT_EQ(Declared("list-style: url(\"a b.png\") circle"), "D list-style-type: circle\n");
  EXPECT_EQ(Declared("list-style: URL(dot.png) Inside"), "D list-style-type: disc\n");
  // With another marker type declared, a `none` applies to the picture; alone,
  // it applies to both.
  EXPECT_EQ(Declared("list-style: none disc"), "D list-style-type: disc\n");
  EXPECT_EQ(Declared("list-style: upper-alpha none"), "D list-style-type: upper-alpha\n");
  EXPECT_EQ(Declared("list-style: none inside"), "D list-style-type: none\n");
  EXPECT_EQ(Declared("list-style: none none"), "D list-style-type: none\n");
  // A marker type that is left out is a disc, as CSS specifies.
  EXPECT_EQ(Declared("list-style: inside"), "D list-style-type: disc\n");
  EXPECT_EQ(Declared("list-style: url(dot.png)"), "D list-style-type: disc\n");
  EXPECT_EQ(Declared("list-style: inherit"), "D list-style-type: inherit\n");
  EXPECT_EQ(Declared("list-style: initial !important"), "D list-style-type: initial !important\n");
  // Two marker types, or a value that is none of the three parts.
  EXPECT_EQ(Declared("list-style: disc circle"), "X value: list-style: disc circle\n");
  EXPECT_EQ(Declared("list-style: disc 2px"), "X value: list-style: disc 2px\n");
  EXPECT_EQ(Declared("list-style: url(dot.png"), "X value: list-style: url(dot.png\n");
  EXPECT_EQ(Declared("list-style: url()x"), "X value: list-style: url()x\n");
  EXPECT_EQ(Declared("list-style: inherit disc"), "X value: list-style: inherit disc\n");
  EXPECT_EQ(Declared("list-style:"), "X value: list-style:\n");
  // CssReader drops a kind of marker that it does not read, and drops the
  // properties for the other two parts by name.
  EXPECT_EQ(Declared("list-style-type: lower-greek"), "X value: list-style-type: lower-greek\n");
  EXPECT_EQ(Declared("list-style-type: disc inside"), "X value: list-style-type: disc inside\n");
  EXPECT_EQ(Declared("list-style-position: inside"), "X property: list-style-position\n");
  EXPECT_EQ(Declared("list-style-image: none"), "X property: list-style-image\n");
}

TEST(CssReader, ReadsTheTopAndBottomBorders) {
  EXPECT_EQ(Declared("border-top-style: solid"), "D border-top-style: solid\n");
  EXPECT_EQ(Declared("border-bottom-style: Hidden"), "D border-bottom-style: hidden\n");
  EXPECT_EQ(Declared("border-top-width: 2px"), "D border-top-width: 2px\n");
  EXPECT_EQ(Declared("border-bottom-width: 0.1em"), "D border-bottom-width: 0.1em\n");
  // The widths by name are 1, 3 and 5 pixels.
  EXPECT_EQ(Declared("border-top-width: thin"), "D border-top-width: 1px\n");
  EXPECT_EQ(Declared("border-top-width: MEDIUM"), "D border-top-width: 3px\n");
  EXPECT_EQ(Declared("border-bottom-width: thick"), "D border-bottom-width: 5px\n");
  EXPECT_EQ(Declared("border-top-width: inherit"), "D border-top-width: inherit\n");
  // No width is a percentage or negative, and a line style that CSS does not
  // define is not a line.
  EXPECT_EQ(Declared("border-top-width: 10%"), "X value: border-top-width: 10%\n");
  EXPECT_EQ(Declared("border-top-width: -1px"), "X value: border-top-width: -1px\n");
  EXPECT_EQ(Declared("border-top-style: wavy"), "X value: border-top-style: wavy\n");
  // CssReader does not read the left and right sides, or a color.
  EXPECT_EQ(Declared("border-left-style: solid"), "X property: border-left-style\n");
  EXPECT_EQ(Declared("border-color: red"), "X property: border-color\n");
  EXPECT_EQ(Declared("border-left: 1px solid"), "X property: border-left\n");
}

TEST(CssReader, ExpandsBorderIntoTheTopAndBottomBorders) {
  EXPECT_EQ(Declared("border: 1px solid #000"),
            "D border-top-style: solid\nD border-bottom-style: solid\nD border-top-width: 1px\n"
            "D border-bottom-width: 1px\n");
  // In any order; a style that is left out is no line, and a width that is left
  // out is medium.
  EXPECT_EQ(Declared("border: red dotted"),
            "D border-top-style: dotted\nD border-bottom-style: dotted\nD border-top-width: 3px\n"
            "D border-bottom-width: 3px\n");
  EXPECT_EQ(Declared("border: none"),
            "D border-top-style: none\nD border-bottom-style: none\nD border-top-width: 3px\n"
            "D border-bottom-width: 3px\n");
  EXPECT_EQ(Declared("border: 0"),
            "D border-top-style: none\nD border-bottom-style: none\nD border-top-width: 0px\n"
            "D border-bottom-width: 0px\n");
  EXPECT_EQ(Declared("border: inherit"),
            "D border-top-style: inherit\nD border-bottom-style: inherit\nD border-top-width: inherit\n"
            "D border-bottom-width: inherit\n");
  // One side alone.
  EXPECT_EQ(Declared("border-top: thin solid rgb(0, 0, 0)"), "D border-top-style: solid\nD border-top-width: 1px\n");
  EXPECT_EQ(Declared("border-bottom: #abcd inset 2pt !important"),
            "D border-bottom-style: inset !important\nD border-bottom-width: 2.667px !important\n");
  EXPECT_EQ(Declared("border-top: currentColor"), "D border-top-style: none\nD border-top-width: 3px\n");
  // Two values of one kind, a color that is not valid, a keyword that every
  // property accepts among other values, or nothing at all: not a border.
  EXPECT_EQ(Declared("border: solid dashed"), "X value: border: solid dashed\n");
  EXPECT_EQ(Declared("border: 1px 2px"), "X value: border: 1px 2px\n");
  EXPECT_EQ(Declared("border: red blue"), "X value: border: red blue\n");
  EXPECT_EQ(Declared("border: #12 solid"), "X value: border: #12 solid\n");
  EXPECT_EQ(Declared("border: 1px inherit"), "X value: border: 1px inherit\n");
  EXPECT_EQ(Declared("border: solid 10%"), "X value: border: solid 10%\n");
  EXPECT_EQ(Declared("border:"), "X value: border:\n");
}

TEST(CssReader, KeepsOnlyTheTopAndBottomOfBorderStyleAndWidth) {
  EXPECT_EQ(Declared("border-style: solid"), "D border-top-style: solid\nD border-bottom-style: solid\n");
  EXPECT_EQ(Declared("border-style: solid none"), "D border-top-style: solid\nD border-bottom-style: solid\n");
  EXPECT_EQ(Declared("border-style: none solid dotted"), "D border-top-style: none\nD border-bottom-style: dotted\n");
  EXPECT_EQ(Declared("border-style: none solid double groove"),
            "D border-top-style: none\nD border-bottom-style: double\n");
  EXPECT_EQ(Declared("border-width: 1px 0 thick"), "D border-top-width: 1px\nD border-bottom-width: 5px\n");
  EXPECT_EQ(Declared("border-width: initial"), "D border-top-width: initial\nD border-bottom-width: initial\n");
  EXPECT_EQ(Declared("border-style: solid solid solid solid solid"),
            "X value: border-style: solid solid solid solid solid\n");
  EXPECT_EQ(Declared("border-width: 1px solid"), "X value: border-width: 1px solid\n");
  EXPECT_EQ(Declared("border-style: solid inherit"), "X value: border-style: solid inherit\n");
}

TEST(CssReader, ExpandsTheFontShorthand) {
  EXPECT_EQ(Declared("font: 12px serif"),
            "D font-style: normal\nD font-variant: normal\nD font-variant-numeric: normal\nD font-weight: normal\n"
            "D font-size: 12px\n"
            "D line-height: normal\nD font-family: serif\n");
  EXPECT_EQ(Declared("font: italic small-caps bold 1.2em/1.5 \"Gill Sans\", sans-serif"),
            "D font-style: italic\nD font-variant: small-caps\nD font-variant-numeric: normal\nD font-weight: bold\n"
            "D font-size: 1.2em\n"
            "D line-height: 1.5\nD font-family: gill sans, sans-serif\n");
  EXPECT_EQ(Declared("font: 700 normal large/120% Georgia"),
            "D font-style: normal\nD font-variant: normal\nD font-variant-numeric: normal\nD font-weight: 700\n"
            "D font-size: large\n"
            "D line-height: 120%\nD font-family: georgia\n");
  EXPECT_EQ(Declared("font: inherit"),
            "D font-style: inherit\nD font-variant: inherit\nD font-variant-numeric: inherit\nD font-weight: inherit\n"
            "D font-size: inherit\n"
            "D line-height: inherit\nD font-family: inherit\n");
  // Spaces on either side of the slash, or on both, change nothing.
  const std::string tight = Declared("font: bold 1em/1.2 serif");
  EXPECT_NE(tight.find("D line-height: 1.2\n"), std::string::npos) << tight;
  EXPECT_NE(tight.find("D font-family: serif\n"), std::string::npos) << tight;
  EXPECT_EQ(Declared("font: bold 1em / 1.2 serif"), tight);
  EXPECT_EQ(Declared("font: bold 1em /1.2 serif"), tight);
  EXPECT_EQ(Declared("font: bold 1em/ 1.2 serif"), tight);
  EXPECT_EQ(Declared("font: bold 1em\t/\n1.2 serif"), tight);
  // A slash needs a line height after it, and a family after that.
  EXPECT_EQ(Declared("font: 1em / serif"), "X value: font: 1em / serif\n");
  EXPECT_EQ(Declared("font: 1em /"), "X value: font: 1em /\n");
  EXPECT_EQ(Declared("font: 1em / 1.2"), "X value: font: 1em / 1.2\n");
  // With no size or no family, it is not a font, and neither is one of the
  // names of a system font.
  EXPECT_EQ(Declared("font: bold serif"), "X value: font: bold serif\n");
  EXPECT_EQ(Declared("font: bold 2em"), "X value: font: bold 2em\n");
  EXPECT_EQ(Declared("font: caption"), "X value: font: caption\n");
}

TEST(CssReader, ConvertsEveryUnitOfLengthToOneOfFour) {
  EXPECT_EQ(Declared("width: 12pt"), "D width: 16px\n");
  EXPECT_EQ(Declared("width: 1pc"), "D width: 16px\n");
  EXPECT_EQ(Declared("width: 0.5in"), "D width: 48px\n");
  EXPECT_EQ(Declared("width: 2.54cm"), "D width: 96px\n");
  EXPECT_EQ(Declared("width: 25.4mm"), "D width: 96px\n");
  EXPECT_EQ(Declared("width: 101.6Q"), "D width: 96px\n");
  EXPECT_EQ(Declared("width: 10pt"), "D width: 13.333px\n");
  EXPECT_EQ(Declared("width: 3ex"), "D width: 1.5em\n");
  EXPECT_EQ(Declared("width: 2ch"), "D width: 1em\n");
  EXPECT_EQ(Declared("width: 2REM"), "D width: 2rem\n");
  EXPECT_EQ(Declared("width: +4px"), "D width: 4px\n");
  // CssReader truncates a number after the third decimal place.
  EXPECT_EQ(Declared("width: 1.23456em"), "D width: 1.234em\n");
  EXPECT_EQ(Declared("width: 0.0004em"), "D width: 0em\n");
}

TEST(CssReader, ClampsANumberToTheLargestValue) {
  EXPECT_EQ(Declared("width: 99999999999999999999999999px"), "D width: 100000px\n");
  EXPECT_EQ(Declared("text-indent: -99999999999999999999999999em"), "D text-indent: -100000em\n");
  EXPECT_EQ(Declared("width: 99999in"), "D width: 100000px\n");
  EXPECT_EQ(Declared("width: 100000.999px"), "D width: 100000px\n");
}

TEST(CssReader, DropsAValueItDoesNotUnderstand) {
  for (const char* bad : {"width: 50vh",
                          "width: calc(100% - 2em)",
                          "width: -1px",
                          "width: 12",
                          "width: 1 em",
                          "width: em",
                          "width: 1.px",
                          "width: 1e3px",
                          "width: 2e-1em",
                          "width: 12furlongs",
                          "font-size: -1em",
                          "font-size: normal",
                          "font-weight: nomal",
                          "font-weight: 0",
                          "font-weight: 1001",
                          "font-weight: 400.5",
                          "font-weight: 50%",
                          "font-style: bold",
                          "font-variant: all-small-caps",
                          "font-variant-numeric: lining-nums oldstyle-nums",
                          "font-variant-numeric: normal oldstyle-nums",
                          "font-variant-numeric: small-caps",
                          "font-variant-numeric:",
                          "font-family:",
                          "line-height: -1",
                          "text-align: disc",
                          "text-indent: 1em hanging",
                          "text-decoration: #333",
                          "vertical-align: sup",
                          "display: table-cell",
                          "float: center",
                          "page-break-before: column",
                          "page-break-inside: always",
                          "margin-top: 1em 2em",
                          "padding-left: auto",
                          "padding-left: -1px",
                          "height: revert"}) {
    EXPECT_EQ(Declared(bad), "X value: " + std::string(bad) + "\n") << bad;
  }
}

TEST(CssReader, DropsAnUnsupportedPropertyAndReportsItsName) {
  EXPECT_EQ(Declared("color: #333; -webkit-hyphens: auto; Text-Shadow: none; _height: 1px"),
            "X property: color\nX property: -webkit-hyphens\nX property: Text-Shadow\nX property: _height\n");
  // And text that is not a declaration.
  EXPECT_EQ(Declared("margin; : 1em; *zoom: 1; a b: c; ok"),
            "X declaration: margin\nX declaration: : 1em\nX declaration: *zoom: 1\nX declaration: a b: c\n"
            "X declaration: ok\n");
}

TEST(CssReader, MarksImportantDeclarations) {
  EXPECT_EQ(Declared("margin-top: 1em !important"), "D margin-top: 1em !important\n");
  EXPECT_EQ(Declared("margin-top: 1em!IMPORTANT"), "D margin-top: 1em !important\n");
  EXPECT_EQ(Declared("margin: 1em 2em ! important"),
            "D margin-top: 1em !important\nD margin-right: 2em !important\nD margin-bottom: 1em !important\n"
            "D margin-left: 2em !important\n");
  EXPECT_EQ(Declared("font-family: Arial !important"), "D font-family: arial !important\n");
  EXPECT_EQ(Declared("margin-top: 1em important"), "X value: margin-top: 1em important\n");
  EXPECT_EQ(Declared("margin-top: !important"), "X value: margin-top: !important\n");
}

TEST(CssReader, SkipsComments) {
  EXPECT_EQ(
      Read("/* one */ p /* two */ { /* three */ margin-top /* four */ : 1em /* five */ ; /* six */ } /* seven */"),
      "{\nS 0,0,1 p\nD margin-top: 1em\n}\n");
  // A comment that holds characters that would mean something outside a
  // comment; a comment that is never closed; and text that only looks like the
  // start of one.
  EXPECT_EQ(Read("p { /* } ; { \" ' */ margin-top: 1em } /** stars **/ b {} /* i { }"),
            "{\nS 0,0,1 p\nD margin-top: 1em\n}\n{\nS 0,0,1 b\n}\n");
  EXPECT_EQ(Read("p { margin-top: 1em } /"), "{\nS 0,0,1 p\nD margin-top: 1em\n}\n");
  EXPECT_EQ(Read("p / b {}"), "X selector: p / b\nX rule: \n");
}

TEST(CssReader, KeepsWhatIsInsideQuotesAndBracketsAsText) {
  // A brace, a semicolon and a comment's marks inside quotes; a semicolon
  // inside brackets.
  EXPECT_EQ(Read("p { font-family: \"a;b}c/*d*/\", 'e{f'; content: \"}\"; x: url(data:image/png;base64,AA==); "
                 "margin-top: 1em }"),
            "{\nS 0,0,1 p\nD font-family: a;b}c/*d*/, e{f\nX value: content: \"}\"\nX property: x\nD margin-top: "
            "1em\n}\n");
  // A quote with a backslash before it does not end the string.
  EXPECT_EQ(Read("p { font-family: \"a\\\"}\"; margin-top: 1em }"),
            "{\nS 0,0,1 p\nD font-family: a\"}\nD margin-top: 1em\n}\n");
  // A string left open ends with its line, so that a brace after the line is a
  // brace again.
  EXPECT_EQ(Read("p { font-family: \"open;\n margin-top: 1em }\nb {}"),
            "{\nS 0,0,1 p\nD font-family: open; margin-top: 1em\n}\n{\nS 0,0,1 b\n}\n");
}

TEST(CssReader, ReadsTheRulesOfAMediaBlockOnlyIfItIsForAReadingDevice) {
  EXPECT_EQ(Read("@media screen { p { margin-top: 1em } b {} } i {}"),
            "{\nS 0,0,1 p\nD margin-top: 1em\n}\n{\nS 0,0,1 b\n}\n{\nS 0,0,1 i\n}\n");
  EXPECT_EQ(Read("@media print { p { margin-top: 1em } @page { margin: 0 } b {} } i {}"),
            "X media block: print\n{\nS 0,0,1 i\n}\n");
  // One inside another.
  EXPECT_EQ(Read("@media all { @media not amzn-mobi { p {} } @media amzn-kf8 { b {} } u {} } i {}"),
            "{\nS 0,0,1 p\n}\nX media block: amzn-kf8\n{\nS 0,0,1 u\n}\n{\nS 0,0,1 i\n}\n");

  for (const char* yes : {"", "all", "screen", "SCREEN", "only screen", "not print", "not amzn-mobi", "print, screen",
                          "amzn-kf8, all", "screen and (max-width: 400px), screen"}) {
    EXPECT_TRUE(bn::epub::CssMediaApplies(yes)) << yes;
  }
  for (const char* no : {"print", "amzn-mobi", "amzn-kf8", "handheld", "speech", "not screen", "not all",
                         "screen and (max-width: 420px)", "all and (prefers-color-scheme: dark)", "(max-width: 400px)",
                         "not screen and (color)", "not print and (color)", "only", "not", "screen and", "screen print",
                         "print, amzn-kf8", ",", "amzn-kf8 and (max-width: 420px)"}) {
    EXPECT_FALSE(bn::epub::CssMediaApplies(no)) << no;
  }
}

TEST(CssReader, ReportsAnImport) {
  EXPECT_EQ(Read("@import url(a.css);\n@import url(\"b c.css\");\n@import 'd.css';\n@import \"e.css\" screen;\n"
                 "@import url( f.css ) not amzn-mobi;\n@IMPORT \"g.css\""),
            "I a.css\nI b c.css\nI d.css\nI e.css\nI f.css\nI g.css\n");
  // Not an import for print, nor one that names no sheet, nor one with a block.
  EXPECT_EQ(Read("@import \"p.css\" print; @import; @import x.css; @import \"y.css\" { p {} } b {}"),
            "X at-rule: import\nX at-rule: import\nX at-rule: import\nX at-rule: import\n{\nS 0,0,1 b\n}\n");
  // A bracket left open in an import runs on to the next block, not to the end
  // of the sheet.
  EXPECT_EQ(Read("@import url(a.css; p { margin-top: 1em } b {}"), "X at-rule: import\n{\nS 0,0,1 b\n}\n");
  // A semicolon inside brackets is part of the URL.
  EXPECT_EQ(Read("@import url(data:text/css;base64,AA==); b {}"), "I data:text/css;base64,AA==\n{\nS 0,0,1 b\n}\n");
}

TEST(CssReader, SkipsTheOtherAtRulesWithTheirBlocks) {
  EXPECT_EQ(Read("@charset \"utf-8\";\n"
                 "@namespace epub \"http://www.idpf.org/2007/ops\";\n"
                 "@font-face { font-family: \"X\"; src: url(x.ttf) }\n"
                 "@page :left { margin: 1em; @top-left { content: \"}\" } }\n"
                 "@supports (display: grid) { p { margin-top: 1em } @media screen { b {} } }\n"
                 "@-webkit-keyframes spin { from { width: 0 } to { width: 1px } }\n"
                 "@unknown;\n"
                 "p { margin-top: 2em }"),
            "X at-rule: charset\nX at-rule: namespace\nX at-rule: font-face\nX at-rule: page\nX at-rule: supports\n"
            "X at-rule: -webkit-keyframes\nX at-rule: unknown\n{\nS 0,0,1 p\nD margin-top: 2em\n}\n");
  EXPECT_EQ(Read("@media screen; p {}"), "X at-rule: media\n{\nS 0,0,1 p\n}\n");
  EXPECT_EQ(Read("@ { p {} } b {}"), "X at-rule: \n{\nS 0,0,1 b\n}\n");
}

TEST(CssReader, ContinuesAfterAnError) {
  // A brace that closes nothing; a declaration with no semicolon after
  // it; a rule with a block inside it; a semicolon where a rule should be.
  EXPECT_EQ(Read("} p { margin-top: 1em }"), "{\nS 0,0,1 p\nD margin-top: 1em\n}\n");
  EXPECT_EQ(Read("p { margin-top: 1em margin-bottom: 2em; text-indent: 0 }"),
            "{\nS 0,0,1 p\nX value: margin-top: 1em margin-bottom: 2em\nD text-indent: 0px\n}\n");
  EXPECT_EQ(Read("p { b { margin: 0 } text-indent: 1em; float: left } i {}"),
            "{\nS 0,0,1 p\nX declaration: b { margin: 0 } text-indent: 1em\nD float: left\n}\n{\nS 0,0,1 i\n}\n");
  EXPECT_EQ(Read("p; b { float: left }"), "X selector: p; b\nX rule: \n");
  // Brackets left open in a value end with the rule, and not with the
  // sheet.
  EXPECT_EQ(Read("p { width: calc(1em; float: left } b {}"),
            "{\nS 0,0,1 p\nX value: width: calc(1em; float: left\n}\n{\nS 0,0,1 b\n}\n");
  // What may surround a sheet inside a page of HTML, and the byte order mark
  // that some files begin with.
  EXPECT_EQ(Read("\xEF\xBB\xBF<!-- p {} --> b {}"), "{\nS 0,0,1 p\n}\n{\nS 0,0,1 b\n}\n");
  EXPECT_EQ(Read("\xEF\xBB\xBF@import \"a.css\"; p {}"), "I a.css\n{\nS 0,0,1 p\n}\n");
}

TEST(CssReader, ClosesWhatIsOpenAtTheEndOfTheSheet) {
  EXPECT_EQ(Read("p { margin-top: 1em"), "{\nS 0,0,1 p\nD margin-top: 1em\n}\n");
  EXPECT_EQ(Read("p { margin-top: 1em;"), "{\nS 0,0,1 p\nD margin-top: 1em\n}\n");
  EXPECT_EQ(Read("@media screen { p { margin-top: 1em"), "{\nS 0,0,1 p\nD margin-top: 1em\n}\n");
  EXPECT_EQ(Read("p { font-family: \"unclosed"), "{\nS 0,0,1 p\nD font-family: unclosed\n}\n");
  // A rule that never reached its block is not a rule.
  EXPECT_EQ(Read("p { } b, i"), "{\nS 0,0,1 p\n}\n");
  EXPECT_EQ(Read("@font-face { src: url(x)"), "X at-rule: font-face\n");
}

TEST(CssReader, DropsAPreludeOrDeclarationThatIsTooLongAndContinues) {
  std::string selectors;
  while (selectors.size() <= CssReader::kMaxPrelude) {
    selectors += "p.some-class-or-other, ";
  }
  selectors += 'p';
  std::string lines = Read(selectors + " { margin-top: 1em } b {}");
  EXPECT_EQ(lines, "X too long: " + selectors.substr(0, 60) + "\n{\nS 0,0,1 b\n}\n");
  // CssReader reads a prelude one byte shorter than too long.
  const std::string fits = "p" + std::string(CssReader::kMaxPrelude - 2, ' ') + "b";
  EXPECT_EQ(Read(fits + "{}"), "{\nS 0,0,2 p b\n}\n");
  EXPECT_EQ(Read(fits + " {}"), "X too long: " + fits.substr(0, 60) + "\n");

  const std::string family = "font-family: " + std::string(CssReader::kMaxDeclaration, 'x');
  lines = Read("p { " + family + "; margin-top: 1em } b {}");
  EXPECT_EQ(lines, "{\nS 0,0,1 p\nX too long: " + family.substr(0, 60) + "\nD margin-top: 1em\n}\n{\nS 0,0,1 b\n}\n");
}

// Returns a sheet with something of every kind in it.
std::string EverySort() {
  std::string sheet = "\xEF\xBB\xBF@charset \"utf-8\";\n@import url(\"more.css\");\n/* a comment */\n";
  for (int i = 0; i < 60; ++i) {
    sheet += "p.c" + std::to_string(i) + ", div#d" + std::to_string(i) +
             " > span.a.b, h1 + p, a:link {\n"
             "  margin: " +
             std::to_string(i) +
             "px 1em; font: italic bold 12pt/1.5 \"A Face\", serif;\n"
             "  color: #" +
             std::to_string(100000 + i) + "; text-indent: -" + std::to_string(i) +
             ".5em !important;\n"
             "  content: \"}{;\"; width: calc(100% - " +
             std::to_string(i) +
             "px);\n}\n"
             "@media not amzn-mobi { .k" +
             std::to_string(i) +
             "::first-letter { float: left; font-size: 3em } }\n"
             "@media print { .k { display: none } }\n"
             "@font-face { font-family: F; src: url(data:font/ttf;base64,AAAA) }\n";
  }
  return sheet;
}

TEST(CssReader, ReportsTheSameHoweverTheSourceSplitsTheSheet) {
  const std::string sheet = EverySort();
  const std::string whole = Read(sheet, sheet.size());
  EXPECT_GT(whole.size(), 20'000U);
  for (const std::size_t pieceBytes : {1U, 2U, 3U, 7U, 64U, 1000U, 1024U}) {
    EXPECT_EQ(Read(sheet, pieceBytes), whole) << pieceBytes;
  }
}

TEST(CssReader, ReadsOneChunkAtEachStepAndNoMore) {
  const std::string sheet = EverySort();
  PieceSource source(sheet, 4096);
  Recorder recorder;
  CssReader reader;
  reader.Begin(source, recorder);
  EXPECT_EQ(source.Calls(), 0) << "nothing is read until the first step";
  std::size_t steps = 0;
  bool more = true;
  while (more) {
    const std::size_t takenBefore = source.Taken();
    const int readsBefore = source.Calls();
    more = reader.Step();
    ++steps;
    EXPECT_EQ(source.Calls() - readsBefore, 1);
    EXPECT_LE(source.Taken() - takenBefore, CssReader::kChunkBytes);
    EXPECT_EQ(reader.Finished(), !more);
  }
  EXPECT_EQ(steps, ((sheet.size() + CssReader::kChunkBytes - 1) / CssReader::kChunkBytes) + 1);
  // Once the sheet has ended, a step does nothing.
  EXPECT_FALSE(reader.Step());
  EXPECT_EQ(static_cast<std::size_t>(source.Calls()), steps);
}

TEST(CssReader, CountsWhatItReportedAndWhatItDropped) {
  const std::string sheet =
      "p, b:hover, i[x=], u ~ s, q::first-line, 1 { margin: 0; color: red; width: 1vh; oops }\n"
      "a:visited { }\n@font-face { }\n@media print { }\n"
      "em { font-family: " +
      std::string(600, 'x') + " }";
  PieceSource source(sheet, 4096);
  Recorder recorder;
  CssReader reader;
  EXPECT_EQ(reader.Read(source, recorder), CssStatus::kOk);
  EXPECT_EQ(reader.Rules(), 2U);
  EXPECT_EQ(reader.Declarations(), 4U);
  EXPECT_EQ(reader.Dropped(CssDropped::kSelectorPseudoClass), 2U);
  EXPECT_EQ(reader.Dropped(CssDropped::kSelectorAttribute), 1U);
  EXPECT_EQ(reader.Dropped(CssDropped::kSelectorCombinator), 1U);
  EXPECT_EQ(reader.Dropped(CssDropped::kSelectorPseudoElement), 1U);
  EXPECT_EQ(reader.Dropped(CssDropped::kSelectorOther), 1U);
  EXPECT_EQ(reader.Dropped(CssDropped::kRule), 1U);
  EXPECT_EQ(reader.Dropped(CssDropped::kProperty), 1U);
  EXPECT_EQ(reader.Dropped(CssDropped::kValue), 1U);
  EXPECT_EQ(reader.Dropped(CssDropped::kDeclaration), 1U);
  EXPECT_EQ(reader.Dropped(CssDropped::kAtRule), 1U);
  EXPECT_EQ(reader.Dropped(CssDropped::kMedia), 1U);
  EXPECT_EQ(reader.Dropped(CssDropped::kTooLong), 1U);
  // Every kind has its own name.
  std::vector<std::string> names;
  for (std::size_t kind = 0; kind < bn::epub::kCssDroppedKinds; ++kind) {
    names.emplace_back(bn::epub::CssDroppedName(static_cast<CssDropped>(kind)));
    EXPECT_NE(names.back(), "unknown");
  }
  std::ranges::sort(names);
  EXPECT_EQ(std::ranges::adjacent_find(names), names.end());
}

TEST(CssReader, DoesNothingBeforeBeginAndCanReadOneSheetAfterAnother) {
  CssReader reader;
  EXPECT_EQ(reader.Status(), CssStatus::kNotStarted);
  EXPECT_FALSE(reader.Step());
  EXPECT_FALSE(reader.Finished());

  Recorder recorder;
  // The first sheet stops in the middle of everything that it can stop in the
  // middle of.
  PieceSource first("@media screen { p { font-family: \"a /* b", 4096);
  EXPECT_EQ(reader.Read(first, recorder), CssStatus::kOk);
  EXPECT_EQ(reader.Rules(), 1U);
  recorder.lines.clear();
  PieceSource second("b { float: left }", 4096);
  EXPECT_EQ(reader.Read(second, recorder), CssStatus::kOk);
  EXPECT_EQ(recorder.lines, "{\nS 0,0,1 b\nD float: left\n}\n");
  EXPECT_EQ(reader.Rules(), 1U);
  EXPECT_EQ(reader.Declarations(), 1U);
  EXPECT_STREQ(bn::epub::CssStatusName(CssStatus::kOk), "ok");
  EXPECT_STREQ(bn::epub::CssStatusName(CssStatus::kNotStarted), "not started");
}

TEST(CssReader, ReportsASourceThatFails) {
  const std::string sheet = "p { margin-top: 1em }\n" + std::string(3000, ' ') + "b { float: left }";
  PieceSource source(sheet, 1000);
  source.FailAt(2000);
  Recorder recorder;
  CssReader reader;
  EXPECT_EQ(reader.Read(source, recorder), CssStatus::kSourceFailed);
  EXPECT_FALSE(reader.Finished());
  EXPECT_EQ(source.Calls(), 3);
  // CssReader reported what came before the failure.
  EXPECT_EQ(recorder.lines, "{\nS 0,0,1 p\nD margin-top: 1em\n}\n");
  EXPECT_FALSE(reader.Step());
  EXPECT_STREQ(bn::epub::CssStatusName(reader.Status()), "source failed");
}

TEST(CssDeclarations, AreReadFromAStyleAttribute) {
  Recorder recorder;
  bn::epub::ReadCssDeclarations(
      "margin-left: 2em; font-weight: 700 !important; color: red; text-align: CENTER;;"
      " font-family: \"a;b\"; width: calc(1px; height: 2px",
      recorder);
  EXPECT_EQ(recorder.lines,
            "D margin-left: 2em\nD font-weight: 700 !important\nX property: color\nD text-align: center\n"
            "D font-family: a;b\nX value: width: calc(1px; height: 2px\n");
  recorder.lines.clear();
  bn::epub::ReadCssDeclarations("", recorder);
  bn::epub::ReadCssDeclarations(" ; ;; ", recorder);
  EXPECT_EQ(recorder.lines, "");
}

TEST(CssDeclarations, OfAStyleAttributeMayHaveCommentsAmongThem) {
  const auto declared = [](std::string_view text) {
    Recorder recorder;
    bn::epub::ReadCssDeclarations(text, recorder);
    return recorder.lines;
  };
  // Before, between and after declarations, whatever is in the comment.
  EXPECT_EQ(declared("/* a */ margin-left: 1em; /* b: c; d */ text-indent: 0; /**/"),
            "D margin-left: 1em\nD text-indent: 0px\n");
  // Inside a declaration, where a comment separates nothing.
  EXPECT_EQ(declared("margin-left/* a; */: /* ( */ 1em /* ' */; text-/**/align: cen/* b */ter ! /* c */ important"),
            "D margin-left: 1em\nD text-align: center !important\n");
  // One that nothing closes runs to the end.
  EXPECT_EQ(declared("margin-left: 1em; text-align: center /* a; text-indent: 0"),
            "D margin-left: 1em\nD text-align: center\n");
  EXPECT_EQ(declared("margin-left: 1em; /*/ text-indent: 0"), "D margin-left: 1em\n");
  // Inside quotes there is no comment, nor after a backslash.
  EXPECT_EQ(declared("font-family: \"a/*b\", 'c*/d'; margin-left: 1em"),
            "D font-family: a/*b, c*/d\nD margin-left: 1em\n");
  EXPECT_EQ(declared(R"(font-family: a\/*b; margin-left: 1em)"), "D font-family: a\\/*b\nD margin-left: 1em\n");
  // A declaration with a comment inside it may be as long as one in a sheet.
  const std::string name(CssReader::kMaxDeclaration - 15, 'n');
  const std::string whole = "font-family: \"" + name + "\"";
  ASSERT_EQ(whole.size(), CssReader::kMaxDeclaration);
  const std::string after = "; margin-left: 1em";
  EXPECT_EQ(declared("font-family:/* a */ \"" + name + "\"" + after), declared(whole + after));
  EXPECT_EQ(declared("font-family:/* a */ \"n" + name + "\"" + after),
            "X too long: " + ("font-family: \"" + name).substr(0, 60) + "\nD margin-left: 1em\n");
}

TEST(CssFamilies, AreSplitFromAListOneAtATime) {
  const auto names = [](std::string_view list, std::size_t room = 64) {
    std::vector<char> name(room);
    std::string out;
    for (std::string_view one = bn::epub::CssNextFamily(list, name); !one.empty();
         one = bn::epub::CssNextFamily(list, name)) {
      out += "[" + std::string(one) + "]";
    }
    return out;
  };
  EXPECT_EQ(names("Georgia, \"Times New Roman\", 'Gill  Sans' ,serif"), "[georgia][times new roman][gill sans][serif]");
  // A run of spaces becomes one, and none is kept at either end; a comma inside
  // quotes is part of the name; empty names are skipped.
  EXPECT_EQ(names("  Helvetica   Neue  ,, \"a, b\" , ,x"), "[helvetica neue][a, b][x]");
  EXPECT_EQ(names(""), "");
  EXPECT_EQ(names(" , ,"), "");
  EXPECT_EQ(names("\"unclosed, serif"), "[unclosed, serif]");
  EXPECT_EQ(names("\"a\\\"b\""), "[a\"b]");
  // CssNextFamily cuts a name longer than there is room for, and then finds the
  // next.
  EXPECT_EQ(names("abcdefghij, k", 4), "[abcd][k]");
  // Letters outside ASCII are kept as they are.
  EXPECT_EQ(names("\"\xE3\x83\x92\xE3\x83\xA9\xE3\x82\xAE\xE3\x83\x8E\", Mincho"),
            "[\xE3\x83\x92\xE3\x83\xA9\xE3\x82\xAE\xE3\x83\x8E][mincho]");
}

TEST(CssReader, FinishesReadingAnySequenceOfBytes) {
  // Sheets with bytes changed, removed and inserted at random, and bytes that
  // never were a sheet: CssReader reads each to its end, a piece at a step.
  const std::string sheet = EverySort().substr(0, 3000);
  std::mt19937 rng(20261115);  // NOLINT(bugprone-random-generator-seed): the same run every time.
  const auto below = [&rng](std::size_t limit) -> std::size_t { return rng() % limit; };
  const std::string_view marks = "{}()[];:,\"'\\/*@!.#> \n";
  for (int round = 0; round < 400; ++round) {
    std::string damaged = round % 8 == 7 ? std::string(below(2000), '\0') : sheet;
    const std::size_t changes = 1 + below(12);
    for (std::size_t change = 0; change < changes && !damaged.empty(); ++change) {
      const std::size_t at = below(damaged.size());
      switch (below(4)) {
        case 0:
          damaged[at] = static_cast<char>(below(256));
          break;
        case 1:
          damaged[at] = marks[below(marks.size())];
          break;
        case 2:
          damaged.erase(at, below(40));
          break;
        default: {
          const std::size_t count = 1 + below(3);
          const char mark = marks[below(marks.size())];
          damaged.insert(at, std::string(count, mark));
          break;
        }
      }
    }
    if (round % 8 == 7) {
      for (char& ch : damaged) {
        ch = static_cast<char>(below(256));
      }
    }
    PieceSource source(damaged, 1 + below(1500));
    Recorder recorder;
    CssReader reader;
    reader.Begin(source, recorder);
    std::size_t steps = 0;
    while (reader.Step()) {
      ++steps;
      ASSERT_LE(steps, damaged.size() + 2) << round;
    }
    ASSERT_EQ(reader.Status(), CssStatus::kOk) << round;
    ASSERT_TRUE(reader.Finished()) << round;
    // CssReader reports rules whole and in order, and counts them as it reports
    // them.
    ASSERT_FALSE(recorder.outOfOrder) << round;
    ASSERT_FALSE(recorder.inRule) << round;
    ASSERT_EQ(recorder.begun, recorder.ended) << round;
    ASSERT_EQ(reader.Rules(), recorder.ended) << round;
  }
}

}  // namespace
