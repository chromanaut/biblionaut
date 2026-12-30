#include "epub/style_stack.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "core/byte_source.h"
#include "epub/css.h"
#include "epub/css_rules.h"
#include "epub/xml.h"
#include "style_text.h"

// The computed style of each element of a document (epub/style_stack.h).

namespace {

using bn::epub::ElementStyle;
using bn::epub::StyleDisplay;
using bn::epub::StyleLeftOut;
using bn::epub::StyleLength;
using bn::epub::StyleQuote;
using bn::epub::StyleStack;
using bn::epub::TextStyle;
using bn::test::LengthText;
using bn::test::StyleSetting;

std::span<const std::uint8_t> Bytes(std::string_view text) {
  // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): characters, as the bytes they are.
  return {reinterpret_cast<const std::uint8_t*>(text.data()), text.size()};
}

std::string Bits(std::uint16_t bits) {
  constexpr std::array<const char*, 8> kNames = {"bold",       "italic", "underline", "line-through",
                                                 "small-caps", "raised", "lowered",   "oldstyle-nums"};
  std::string out;
  for (std::size_t i = 0; i < kNames.size(); ++i) {
    if (((std::uint32_t{bits} >> i) & 1U) != 0) {
      out += (out.empty() ? "" : " ") + std::string(kNames.at(i));
    }
  }
  return out;
}

const char* Book(bool fromBook) { return fromBook ? " book" : ""; }

// How text is styled, as the parts of its style that differ from the style of
// text inside no element, each under a name.
using Parts = std::vector<std::pair<std::string, std::string>>;

void TextParts(const TextStyle& text, const StyleStack& stack, Parts& parts) {
  if (text.size != 1000 || text.sizeFromBook) {
    parts.emplace_back("size", std::to_string(text.size) + Book(text.sizeFromBook));
  }
  if (text.bits != 0) {
    parts.emplace_back("text", Bits(text.bits));
  }
  if (text.fromBook != 0) {
    parts.emplace_back("book", Bits(text.fromBook));
  }
  if (text.family != bn::epub::CssFamilyClass::kUnset || text.familyFromBook) {
    parts.emplace_back("family", std::string(bn::epub::CssFamilyClassName(text.family)) + Book(text.familyFromBook));
  }
  if (text.language != 0) {
    parts.emplace_back("language", std::string(stack.Language(text.language)));
  }
  if (text.transform != bn::epub::StyleTransform::kNone) {
    parts.emplace_back("transform", bn::epub::StyleTransformName(text.transform));
  }
  if (text.letterSpacing != 0) {
    parts.emplace_back("spacing", std::to_string(text.letterSpacing));
  }
}

// The four sides of a margin or a padding, top, right, bottom and left, with a
// `*` after each side that the book declared; empty if every side is zero and
// undeclared.
std::string Sides(const std::array<StyleLength, 4>& sides, std::uint8_t fromBook, bool leftAuto, bool rightAuto) {
  std::string out;
  bool any = false;
  for (std::size_t side = 0; side < sides.size(); ++side) {
    const bool book = ((std::uint32_t{fromBook} >> side) & 1U) != 0;
    const bool isAuto = (side == bn::epub::kStyleLeft && leftAuto) || (side == bn::epub::kStyleRight && rightAuto);
    any = any || book || !sides.at(side).IsZero();
    out += (side == 0 ? "" : " ") + (isAuto ? std::string("auto") : LengthText(sides.at(side))) + (book ? "*" : "");
  }
  return any ? out : "";
}

// An element's computed style, as the parts of it that differ from the style of
// an element that declares nothing and is inside no element, each under a name.
Parts ComesTo(const ElementStyle& said, const StyleStack& stack) {
  Parts parts;
  if (said.display != StyleDisplay::kInline) {
    parts.emplace_back("display", bn::epub::StyleDisplayName(said.display));
  }
  if (said.display == StyleDisplay::kNone) {
    return parts;
  }
  TextParts(said.text, stack, parts);
  if (said.align != bn::epub::StyleAlign::kUnset || said.alignFromBook) {
    parts.emplace_back("align", std::string(bn::epub::StyleAlignName(said.align)) + Book(said.alignFromBook));
  }
  if (said.hasIndent) {
    parts.emplace_back("indent", LengthText(said.indent) + Book(said.indentFromBook));
  }
  if (said.lineHeight.kind == bn::epub::StyleLineHeight::Kind::kMultiple) {
    parts.emplace_back("lines", "x" + std::to_string(said.lineHeight.multiple) + Book(said.lineHeightFromBook));
  } else if (said.lineHeight.kind == bn::epub::StyleLineHeight::Kind::kLength) {
    parts.emplace_back("lines", LengthText(said.lineHeight.length) + Book(said.lineHeightFromBook));
  } else if (said.lineHeightFromBook) {
    parts.emplace_back("lines", "normal book");
  }
  if (said.display == StyleDisplay::kListItem) {
    parts.emplace_back("marker", std::string(bn::epub::StyleMarkerName(said.marker)) + Book(said.markerFromBook));
  }
  if (said.rightToLeft) {
    parts.emplace_back("direction", "right-to-left");
  }
  if (said.whiteSpace != bn::epub::StyleWhiteSpace::kCollapsed) {
    parts.emplace_back("spaces", bn::epub::StyleWhiteSpaceName(said.whiteSpace));
  }
  if (const std::string margin = Sides(said.margin, said.marginFromBook, said.marginLeftAuto, said.marginRightAuto);
      !margin.empty()) {
    parts.emplace_back("margin", margin);
  }
  if (const std::string padding = Sides(said.padding, said.paddingFromBook, false, false); !padding.empty()) {
    parts.emplace_back("padding", padding);
  }
  if (said.hasWidth) {
    parts.emplace_back("width", LengthText(said.width));
  }
  if (said.invisible || said.transparent) {
    parts.emplace_back("hidden", std::string(said.invisible ? "invisible" : "") +
                                     (said.invisible && said.transparent ? " " : "") +
                                     (said.transparent ? "transparent" : ""));
  }
  if (!said.ShowsText()) {
    parts.emplace_back("shows", said.ShowsPictures() ? "pictures" : "nothing");
  }
  if (said.hasHeight) {
    parts.emplace_back("height", LengthText(said.height));
  }
  std::string borders;
  for (const auto& [side, name] :
       {std::pair{bn::epub::kStyleTop, "top"}, std::pair{bn::epub::kStyleBottom, "bottom"}}) {
    const bool line = ((std::uint32_t{said.borders} >> side) & 1U) != 0;
    const bool book = ((std::uint32_t{said.bordersFromBook} >> side) & 1U) != 0;
    if (line || book) {
      borders += std::string(line ? "" : "no-") + name + (book ? "* " : " ");
    }
  }
  if (!borders.empty()) {
    borders.pop_back();
    parts.emplace_back("border", borders);
  }
  if (said.floated != bn::epub::StyleFloat::kNone) {
    parts.emplace_back("float", said.floated == bn::epub::StyleFloat::kLeft ? "left" : "right");
  }
  std::string breaks;
  if (said.breakBefore) {
    breaks += "before ";
  }
  if (said.breakAfter) {
    breaks += "after ";
  }
  if (said.keepWithPrevious) {
    breaks += "keep-with-previous ";
  }
  if (said.keepWithNext || said.keepWithNextFromBook) {
    breaks +=
        std::string(said.keepWithNext ? "keep-with-next" : "not-with-next") + (said.keepWithNextFromBook ? "* " : " ");
  }
  if (said.keepTogether) {
    breaks += "keep-together ";
  }
  if (!breaks.empty()) {
    breaks.pop_back();
    parts.emplace_back("breaks", breaks);
  }
  if (said.before != StyleQuote::kNone) {
    parts.emplace_back("before", bn::epub::StyleQuoteName(said.before));
  }
  if (said.after != StyleQuote::kNone) {
    parts.emplace_back("after", bn::epub::StyleQuoteName(said.after));
  }
  if (said.noQuotes) {
    parts.emplace_back("quotes", "none");
  }
  if (said.hasFirstLetter) {
    Parts letter;
    TextParts(said.firstLetter, stack, letter);
    std::string all = said.firstLetterFloated ? "floated" : "set";
    for (const auto& [name, what] : letter) {
      all += ", ";
      all += name;
      all += ' ';
      all += what;
    }
    parts.emplace_back("letter", all);
  }
  return parts;
}

// The result of walking through a document.
struct Walked {
  // A line for each element: a space for each element that contains it, its
  // name, and then ": " and the requested parts of its computed style, each as
  // its name and its value, with "; " between them.
  std::string lines;
  std::array<std::uint32_t, bn::epub::kStyleLeftOutKinds> leftOut{};
  std::vector<std::string> languages;
};

// Walks through `document` with a cascade over the rules of `sheet` and a
// StyleStack that keeps `levels` open elements. `only` names the parts to
// report, with spaces between them; an empty `only` reports every part.
Walked Walk(std::string_view only, std::string_view sheet, std::string_view document, std::size_t levels = 32) {
  class Walker final : public bn::epub::XmlHandler {
   public:
    Walker(bn::epub::CssCascade& cascade, StyleStack& stack, Walked& walked, std::string_view only, std::size_t levels)
        : cascade_(cascade), stack_(stack), walked_(walked), only_(" " + std::string(only) + " "), levels_(levels) {}

    void OnStartElement(std::string_view name, const bn::epub::XmlAttributes& attributes) noexcept override {
      const std::size_t depth = stack_.Depth();
      bn::epub::CssStyle style;
      bn::epub::CssStyle firstLetter;
      cascade_.Open(name, attributes, style, firstLetter);
      ElementStyle said;
      stack_.Open(name, attributes, style, firstLetter, said);
      EXPECT_EQ(stack_.Depth(), depth + 1);
      // The stack recalls what is shown, of an element that it keeps.
      if (depth < levels_) {
        EXPECT_EQ(stack_.ShowsText(depth), said.ShowsText());
        EXPECT_EQ(stack_.ShowsPictures(depth), said.ShowsPictures());
      }
      std::string told;
      for (const auto& [part, what] : ComesTo(said, stack_)) {
        if (only_ == "  " || only_.find(" " + part + " ") != std::string::npos) {
          told += told.empty() ? "" : "; ";
          told += part;
          told += ' ';
          told += what;
        }
      }
      walked_.lines += std::string(depth, ' ') + std::string(name) + (told.empty() ? "" : ": " + told) + "\n";
      afters_.push_back(said.after);
    }
    void OnEndElement(std::string_view /*name*/) noexcept override {
      // At its end, the stack recalls what the element generates there.
      EXPECT_EQ(stack_.After(stack_.Depth() - 1), afters_.back());
      afters_.pop_back();
      cascade_.Close();
      stack_.Close();
    }
    void OnText(std::string_view /*text*/) noexcept override {}
    void OnEntity(std::string_view /*name*/) noexcept override {}

   private:
    bn::epub::CssCascade& cascade_;
    StyleStack& stack_;
    Walked& walked_;
    std::string only_;
    std::size_t levels_;
    std::vector<StyleQuote> afters_;
  };

  std::vector<std::uint8_t> tableMemory(65536);
  bn::epub::CssRules rules(tableMemory);
  std::uint8_t number = 0;
  EXPECT_TRUE(rules.BeginSheet(number));
  bn::core::MemoryByteSource sheetSource(Bytes(sheet));
  bn::epub::CssReader reader;
  EXPECT_EQ(reader.Read(sheetSource, rules), bn::epub::CssStatus::kOk);
  rules.EndSheet();
  EXPECT_EQ(rules.LeftOutForRoom() + rules.LeftOutForNodes(), 0U);

  std::vector<std::uint8_t> cascadeMemory(8192);
  bn::epub::CssCascade cascade(rules, cascadeMemory);
  const std::array<std::uint8_t, 1> sheets = {number};
  cascade.Begin(sheets);
  std::vector<std::uint8_t> stackMemory(StyleStack::kLanguagesBytes + (levels * StyleStack::kLevelBytes));
  StyleStack stack(stackMemory);
  EXPECT_EQ(stack.Levels(), levels);
  stack.Begin();

  Walked walked;
  std::vector<std::uint8_t> parserMemory(65536);
  bn::epub::XmlParser parser(parserMemory);
  bn::core::MemoryByteSource source(Bytes(document));
  Walker walker(cascade, stack, walked, only, levels);
  EXPECT_EQ(parser.Parse(source, walker), bn::epub::XmlStatus::kOk) << document;
  EXPECT_EQ(stack.Depth(), 0U);
  for (std::size_t kind = 0; kind < walked.leftOut.size(); ++kind) {
    walked.leftOut.at(kind) = stack.LeftOut(static_cast<StyleLeftOut>(kind));
  }
  for (std::size_t language = 1; language <= stack.Languages(); ++language) {
    walked.languages.emplace_back(stack.Language(static_cast<std::uint8_t>(language)));
  }
  return walked;
}

std::string Styles(std::string_view only, std::string_view sheet, std::string_view document) {
  return Walk(only, sheet, document).lines;
}

std::uint32_t LeftOut(const Walked& walked, StyleLeftOut kind) {
  return walked.leftOut.at(std::size_t{std::to_underlying(kind)});
}

TEST(StyleStack, MakesAnElementABlockInlineOrNoneByItsType) {
  EXPECT_EQ(Styles("display", "",
                   "<html><head><title/></head><body><div><span/><li/><unknown/><DIV/></div><table><tr><td/></tr>"
                   "<col/></table><math><mi/></math><ruby><rt/></ruby></body></html>"),
            "html: display block\n"
            " head: display none\n"
            "  title: display none\n"
            " body: display block\n"
            "  div: display block\n"
            "   span\n"
            "   li: display list-item\n"
            "   unknown\n"
            "   DIV: display block\n"
            "  table: display block\n"
            "   tr: display block\n"
            "    td: display block\n"
            "   col: display none\n"
            "  math: display none\n"
            "   mi: display none\n"
            "  ruby\n"
            "   rt: display none\n");
}

TEST(StyleStack, SetsEveryHtmlElementsDisplayAsHtmlSpecifies) {
  for (const char* name : {"address", "article", "aside", "blockquote", "body",   "caption",  "center",     "dd",
                           "details", "dir",     "div",   "dl",         "dt",     "fieldset", "figcaption", "figure",
                           "footer",  "form",    "h1",    "h2",         "h3",     "h4",       "h5",         "h6",
                           "header",  "hgroup",  "hr",    "html",       "legend", "listing",  "main",       "menu",
                           "nav",     "ol",      "p",     "plaintext",  "pre",    "section",  "summary",    "table",
                           "tbody",   "td",      "tfoot", "th",         "thead",  "tr",       "ul",         "xmp"}) {
    EXPECT_EQ(Styles("display", "", "<" + std::string(name) + "/>"), std::string(name) + ": display block\n");
  }
  for (const char* name :
       {"area",     "base",  "basefont", "col", "colgroup", "datalist", "head",  "link",     "math",  "meta", "noembed",
        "noframes", "param", "rp",       "rt",  "script",   "source",   "style", "template", "title", "track"}) {
    EXPECT_EQ(Styles("display", "", "<" + std::string(name) + "/>"), std::string(name) + ": display none\n");
  }
  for (const char* name : {"a",    "abbr",   "b",      "big", "br",   "cite", "code", "del", "dfn",  "em",
                           "i",    "img",    "ins",    "kbd", "mark", "q",    "ruby", "s",   "samp", "small",
                           "span", "strike", "strong", "sub", "sup",  "svg",  "tt",   "u",   "var",  "noscript"}) {
    EXPECT_EQ(Styles("display", "", "<" + std::string(name) + "/>"), std::string(name) + "\n");
  }
  EXPECT_EQ(Styles("display", "", "<li/>"), "li: display list-item\n");
  // A name longer than any in the list, and one that sorts after the last of them, are inline.
  EXPECT_EQ(Styles("", "", "<blockquotes><zz/></blockquotes>"), "blockquotes\n zz\n");
}

TEST(StyleStack, UsesTheBooksDisplayWhenItIsOneOfFourValues) {
  const Walked walked = Walk("display",
                             ".b { display: block } .i { display: inline } .l { display: list-item } "
                             ".n { display: none } .ib { display: inline-block } .init { display: initial } "
                             ".same { display: inherit }",
                             "<d><span class='b'/><p class='i'/><i class='l'/><p class='n'/><div class='ib'/>"
                             "<span class='ib'/><p class='init'/><p class='same'/><li class='b'/></d>");
  EXPECT_EQ(walked.lines,
            "d\n"
            " span: display block\n"
            " p\n"
            " i: display list-item\n"
            " p: display none\n"
            // `inline-block` changes nothing: each element keeps its element type's display.
            " div: display block\n"
            " span\n"
            // `initial` is the property's initial value, which is inline.
            " p\n"
            // And `inherit` counts as no declaration.
            " p: display block\n"
            " li: display block\n");
  // An element's display is its own, and it does not inherit it.
  EXPECT_EQ(LeftOut(walked, StyleLeftOut::kInheritOfOwn), 1U);
}

TEST(StyleStack, HidesOffPageAlternativesAndKeepsOrdinaryOffsets) {
  EXPECT_EQ(Styles("display",
                   ".abs {position:absolute} .far {left:-999em} .near {left:-2em} .rel {position:relative} "
                   ".px {left:-9999px} .rem {left:-100rem} .reset {left:auto !important}",
                   "<d><p class='abs far'><b/></p><img/><p class='abs near'/><p class='far'/>"
                   "<p class='rel far'/><p class='abs px'/><p class='abs rem'/><p class='abs far reset'/></d>"),
            "d\n"
            " p: display none\n"
            "  b: display none\n"
            " img\n"
            " p: display block\n"
            " p: display block\n"
            " p: display block\n"
            " p: display none\n"
            " p: display none\n"
            " p: display block\n");
}

TEST(StyleStack, HidesAllInsideAHiddenElement) {
  EXPECT_EQ(Styles("", ".n { display: none } b { display: block; font-size: 2em }",
                   "<d><p class='n'><b>x<i/></b></p><p hidden=''><b/></p><p hidden='hidden'/><i><b/></i></d>"),
            "d\n"
            // And the stack reports nothing else about it.
            " p: display none\n"
            "  b: display none\n"
            "   i: display none\n"
            " p: display none\n"
            "  b: display none\n"
            " p: display none\n"
            " i: text italic\n"
            "  b: display block; size 2000 book; text bold italic\n");
}

TEST(StyleStack, CountsTheMathematicsAndRubyAnnotationsItLeavesOut) {
  const Walked walked = Walk("display", ".b { display: block } .n { display: none }",
                             "<d><math><mi/><math/></math><ruby><b/><rt/><rp/></ruby><rt class='b'/>"
                             "<p class='n'><math/><rt/></p><p hidden=''><rt/></p><MATH/></d>");
  EXPECT_EQ(walked.lines,
            "d\n"
            " math: display none\n"
            "  mi: display none\n"
            "  math: display none\n"
            // The stack keeps a ruby's base text.
            " ruby\n"
            "  b\n"
            "  rt: display none\n"
            "  rp: display none\n"
            // The stack shows what the book declares shown.
            " rt: display block\n"
            " p: display none\n"
            "  math: display none\n"
            "  rt: display none\n"
            " p: display none\n"
            "  rt: display none\n"
            " MATH: display none\n");
  // The stack counts the first and the last, and the ruby's annotation: not
  // what is inside an element that is already hidden, and not the brackets
  // meant for software that cannot show annotations, which nothing shows.
  EXPECT_EQ(LeftOut(walked, StyleLeftOut::kNotShown), 3U);
  EXPECT_EQ(LeftOut(Walk("", "", "<p><i/></p>"), StyleLeftOut::kNotShown), 0U);
}

TEST(StyleStack, ResolvesAFontSizeToThousandthsOfTheReadersSize) {
  EXPECT_EQ(Styles("size",
                   ".em { font-size: 1.5em } .pc { font-size: 80% } .px { font-size: 12px } .pt { font-size: 12pt } "
                   ".small { font-size: small } .xxs { font-size: xx-small } .xs { font-size: x-small } "
                   ".m { font-size: medium } .l { font-size: large } .xl { font-size: x-large } "
                   ".xxl { font-size: xx-large } .init { font-size: initial } .zero { font-size: 0 }",
                   "<d><a class='em'/><a class='pc'/><a class='px'/><a class='pt'/><a class='small'/><a class='xxs'/>"
                   "<a class='xs'/><a class='m'/><a class='l'/><a class='xl'/><a class='xxl'/><a class='init'/>"
                   "<a class='zero'/><a/></d>"),
            "d\n"
            " a: size 1500 book\n"
            " a: size 800 book\n"
            // A pixel is a sixteenth of the reader's size, and a point four thirds of a pixel.
            " a: size 750 book\n"
            " a: size 1000 book\n"
            " a: size 813 book\n"
            " a: size 563 book\n"
            " a: size 625 book\n"
            " a: size 1000 book\n"
            " a: size 1125 book\n"
            " a: size 1500 book\n"
            " a: size 2000 book\n"
            " a: size 1000 book\n"
            " a: size 0 book\n"
            " a\n");
}

TEST(StyleStack, ResolvesEmsAndPercentagesAgainstTheParentAndRemsAgainstTheRoot) {
  EXPECT_EQ(Styles("size",
                   "html { font-size: 120% } .em { font-size: 1.5em } .pc { font-size: 50% } .rem { font-size: 2rem } "
                   ".same { font-size: inherit } .smaller { font-size: smaller } .larger { font-size: larger } "
                   ".px { font-size: 16px }",
                   "<html><p class='em'><i class='em'><b class='pc'/><b class='rem'/><b class='same'/>"
                   "<b class='smaller'/><b class='larger'/><b class='px'/><u/></i></p></html>"),
            "html: size 1200 book\n"
            " p: size 1800 book\n"
            "  i: size 2700 book\n"
            "   b: size 1350 book\n"
            "   b: size 2400 book\n"
            "   b: size 2700 book\n"
            // Each step is a factor of 1.2: five sixths, and six fifths.
            "   b: size 2250 book\n"
            "   b: size 3240 book\n"
            "   b: size 1000 book\n"
            // An element inside inherits the size around it, still marked as the book's.
            "   u: size 2700 book\n");
  // The document's own element has its rem of the reader's size.
  EXPECT_EQ(Styles("size", "html { font-size: 2rem }", "<html><i/></html>"),
            "html: size 2000 book\n i: size 2000 book\n");
  // The stack clamps a size to the largest that it stores.
  EXPECT_EQ(Styles("size", "p { font-size: 20em }", "<p><p><p><p/></p></p></p>"),
            "p: size 20000 book\n p: size 65535 book\n  p: size 65535 book\n   p: size 65535 book\n");
  // Sizes round to the nearest thousandth, and a half rounds up: one and a half
  // times 1001 is 1501.5, and five sixths of 1001 and of 1003 are 834.17 and
  // 835.83.
  EXPECT_EQ(Styles("size", ".a { font-size: 1.001em } .b { font-size: 1.003em } .h { font-size: 1.5em }",
                   "<d><a class='a'><a class='h'/><small/></a><a class='b'><small/></a></d>"),
            "d\n a: size 1001 book\n  a: size 1502 book\n  small: size 834 book\n a: size 1003 book\n"
            "  small: size 836 book\n");
}

TEST(StyleStack, SizesHeadingsSmallAndBigByTheirElementType) {
  EXPECT_EQ(Styles("size", "",
                   "<d><h1/><h2/><h3/><h4/><h5/><h6/><small/><big/><sup/><sub/><h1><small><small/></small></h1></d>"),
            "d\n"
            " h1: size 2000\n"
            " h2: size 1500\n"
            " h3: size 1170\n"
            " h4\n"
            " h5: size 830\n"
            " h6: size 670\n"
            " small: size 833\n"
            " big: size 1200\n"
            " sup: size 833\n"
            " sub: size 833\n"
            " h1: size 2000\n"
            "  small: size 1667\n"
            "   small: size 1389\n");
  // A size that the book declares for a heading is relative to the size outside
  // it, not to the size the heading would have had. Inside a size that the book
  // set, an element's own step is relative to the book's size.
  EXPECT_EQ(Styles("size", "h1 { font-size: 1.5em } div { font-size: 80% }", "<d><h1/><div><h2><big/></h2></div></d>"),
            "d\n h1: size 1500 book\n div: size 800 book\n  h2: size 1200 book\n   big: size 1440 book\n");
}

TEST(StyleStack, MakesTextBoldAtAWeightOfSixHundredOrMore) {
  EXPECT_EQ(Styles("text book",
                   ".b { font-weight: bold } .n { font-weight: normal } .er { font-weight: bolder } "
                   ".l { font-weight: lighter } .w6 { font-weight: 600 } .w5 { font-weight: 599 } "
                   ".w9 { font-weight: 900 } .same { font-weight: inherit } .init { font-weight: initial }",
                   "<d><a class='b'><a/><a class='n'/><a class='same'/><a class='init'/><a class='l'/></a>"
                   "<a class='er'/><a class='w6'/><a class='w5'/><a class='w9'/><b/><strong/><th/>"
                   "<b class='n'/><b class='b'/><a class='same'/></d>"),
            "d\n"
            " a: text bold; book bold\n"
            "  a: text bold; book bold\n"
            "  a: book bold\n"
            "  a: text bold; book bold\n"
            "  a: book bold\n"
            "  a: book bold\n"
            " a: text bold; book bold\n"
            " a: text bold; book bold\n"
            " a: book bold\n"
            " a: text bold; book bold\n"
            // Bold because of the element type, which is not the book's declaration.
            " b: text bold\n"
            " strong: text bold\n"
            " th: text bold\n"
            " b: book bold\n"
            " b: text bold; book bold\n"
            " a: book bold\n");
}

TEST(StyleStack, SetsItalicAndSmallCapsFromTheBookOrTheElementType) {
  EXPECT_EQ(Styles("text book",
                   ".i { font-style: italic } .o { font-style: oblique } .n { font-style: normal } "
                   ".same { font-style: inherit; font-variant: inherit } .sc { font-variant: small-caps } "
                   ".nc { font-variant: normal }",
                   "<d><a class='i sc'><a/><a class='n nc'/><a class='same'/></a><a class='o'/><i/><em/><cite/><var/>"
                   "<dfn/><address/><em class='n'><i/></em></d>"),
            "d\n"
            " a: text italic small-caps; book italic small-caps oldstyle-nums\n"
            "  a: text italic small-caps; book italic small-caps oldstyle-nums\n"
            "  a: book italic small-caps oldstyle-nums\n"
            "  a: text italic small-caps; book italic small-caps oldstyle-nums\n"
            " a: text italic; book italic\n"
            " i: text italic\n"
            " em: text italic\n"
            " cite: text italic\n"
            " var: text italic\n"
            " dfn: text italic\n"
            " address: text italic\n"
            " em: book italic\n"
            // An element's own slant comes from its element type, whatever was declared outside it.
            "  i: text italic\n");
}

TEST(StyleStack, UsesOldStyleFiguresAsTheBookDeclaresUntilAFontPropertyOverridesThem) {
  EXPECT_EQ(Styles("text book",
                   "body { font-variant-numeric: oldstyle-nums } .t { font-variant-numeric: tabular-nums } "
                   ".sc { font-variant: small-caps } .f { font: 1em serif } "
                   ".same { font-variant-numeric: inherit } .o { font-variant-numeric: oldstyle-nums }",
                   "<body><p><a class='t'><a class='same'/><a class='o'/></a><a class='sc'/><a class='f'/>"
                   "<a class='same'/></p></body>"),
            "body: text oldstyle-nums; book oldstyle-nums\n"
            // Inherited by the elements inside it, as the book's declaration.
            " p: text oldstyle-nums; book oldstyle-nums\n"
            // The book declares that the figures of these are not old-style.
            "  a: book oldstyle-nums\n"
            "   a: book oldstyle-nums\n"
            "   a: text oldstyle-nums; book oldstyle-nums\n"
            // A value of `font-variant`, or of `font`, sets figures to normal.
            "  a: text small-caps; book small-caps oldstyle-nums\n"
            "  a: book bold italic small-caps oldstyle-nums\n"
            "  a: text oldstyle-nums; book oldstyle-nums\n");
}

TEST(StyleStack, AccumulatesUnderlineAndLineThroughFromEveryElementAroundText) {
  EXPECT_EQ(Styles("text book",
                   ".u { text-decoration: underline } .s { text-decoration: line-through } "
                   ".o { text-decoration: overline } .n { text-decoration: none } .same { text-decoration: inherit }",
                   "<d><a class='u'><a class='s'><a class='n'/><a class='o'/><a class='same'/></a></a><u/><ins/><s/>"
                   "<strike/><del/><u class='n'/><u class='s'/><u><s class='n'/></u><p class='u'><b/></p></d>"),
            "d\n"
            " a: text underline; book underline\n"
            "  a: text underline line-through; book underline line-through\n"
            // Nothing removes a line that an element outside draws.
            "   a: text underline line-through; book underline line-through\n"
            "   a: text underline line-through; book underline line-through\n"
            "   a: text underline line-through; book underline line-through\n"
            " u: text underline\n"
            " ins: text underline\n"
            " s: text line-through\n"
            " strike: text line-through\n"
            " del: text line-through\n"
            // What the book declares for the element itself replaces the element's own line.
            " u\n"
            " u: text line-through; book line-through\n"
            " u: text underline\n"
            "  s: text underline\n"
            // And a block's line continues into the elements inside it.
            " p: text underline; book underline\n"
            "  b: text bold underline; book underline\n");
}

TEST(StyleStack, RaisesOrLowersTextOnlyWithinALine) {
  EXPECT_EQ(
      Styles("display text book",
             ".up { vertical-align: super } .top { vertical-align: top } .tt { vertical-align: text-top } "
             ".len { vertical-align: 0.3em } .pc { vertical-align: 50% } .down { vertical-align: sub } "
             ".bot { vertical-align: bottom } .tb { vertical-align: text-bottom } .neg { vertical-align: -2px } "
             ".base { vertical-align: baseline } .mid { vertical-align: middle } .zero { vertical-align: 0 } "
             ".same { vertical-align: inherit } .init { vertical-align: initial } .b { display: block }",
             "<d><a class='up'/><a class='top'/><a class='tt'/><a class='len'/><a class='pc'/><a class='down'/>"
             "<a class='bot'/><a class='tb'/><a class='neg'/><a class='base'/><a class='mid'/><a class='zero'/>"
             "<a class='init'/><sup><i><a class='same'/><a class='base'/><a class='down'/><a class='b'/></i></sup>"
             "<sub/><sup class='base'/><sub class='up'/><td class='top'/><p class='up'><i/></p>"
             "<sup class='b'/></d>"),
      "d\n"
      " a: text raised; book raised lowered\n"
      " a: text raised; book raised lowered\n"
      " a: text raised; book raised lowered\n"
      " a: text raised; book raised lowered\n"
      " a: text raised; book raised lowered\n"
      " a: text lowered; book raised lowered\n"
      " a: text lowered; book raised lowered\n"
      " a: text lowered; book raised lowered\n"
      " a: text lowered; book raised lowered\n"
      " a: book raised lowered\n"
      " a: book raised lowered\n"
      " a: book raised lowered\n"
      " a: book raised lowered\n"
      " sup: text raised\n"
      // Raised text stays raised through the elements inside, which are part of the same line.
      "  i: text italic raised\n"
      "   a: text italic raised; book raised lowered\n"
      // On the baseline of the raised text around it, not of the line.
      "   a: text italic raised; book raised lowered\n"
      "   a: text italic lowered; book raised lowered\n"
      // And ends at a block.
      "   a: display block; text italic\n"
      " sub: text lowered\n"
      " sup: book raised lowered\n"
      " sub: text raised; book raised lowered\n"
      // On an element that is not inline, `vertical-align` does not affect text.
      " td: display block\n"
      " p: display block\n"
      "  i: text italic\n"
      " sup: display block\n");
}

TEST(StyleStack, KeepsTextRaisedOrLoweredInsideAnElementThatIsNeitherRaisedNorLoweredItself) {
  EXPECT_EQ(Styles("text",
                   ".base { vertical-align: baseline } .mid { vertical-align: middle } .zero { vertical-align: 0 } "
                   ".pc { vertical-align: 0% } .init { vertical-align: initial } .up { vertical-align: super }",
                   "<d><sup><a class='base'/><a class='mid'/><a class='zero'/><a class='pc'/><a class='init'/></sup>"
                   "<sub><a class='base'><b/></a><a class='mid'/><a class='zero'/><a class='pc'/><a class='init'/>"
                   "<a class='up'/></sub><sup class='base'><a/></sup></d>"),
            "d\n"
            " sup: text raised\n"
            "  a: text raised\n"
            "  a: text raised\n"
            "  a: text raised\n"
            "  a: text raised\n"
            "  a: text raised\n"
            " sub: text lowered\n"
            "  a: text lowered\n"
            "   b: text bold lowered\n"
            "  a: text lowered\n"
            "  a: text lowered\n"
            "  a: text lowered\n"
            "  a: text lowered\n"
            "  a: text raised\n"
            // The element's own default is what the declaration removes.
            " sup\n"
            "  a\n");
}

TEST(StyleStack, RaisesOrLowersTextThatPositionRelativeMovesWithinALine) {
  const Walked walked = Walk(
      "display text book",
      ".rel { position: relative } .up { top: -0.5em } .down { top: 2px } .bup { bottom: 0.25em } "
      ".bdown { bottom: -1px } .both { top: 1em; bottom: 1em } .zero { top: 0; bottom: 1em } .pc { top: -50% } "
      ".pcb { top: 10%; bottom: 1em } .auto { top: auto; bottom: 1em } .static { position: static } "
      ".abs { position: absolute } .same { position: inherit; top: inherit; bottom: inherit } .b { display: block } "
      // As normalize.css has them.
      "sub.n, sup.n { vertical-align: baseline; position: relative } sup.n { top: -0.5em } sub.n { bottom: -0.25em }",
      "<d><a class='rel up'/><a class='rel down'/><a class='rel bup'/><a class='rel bdown'/><a class='rel both'/>"
      "<a class='rel zero'/><a class='rel pc'/><a class='rel pcb'/><a class='rel auto'/><a class='static up'/>"
      "<a class='abs up'/><a class='up'/><a class='rel same up'/><sup class='n'/><sub class='n'/>"
      "<sup class='rel down'/><sub class='rel up'/>"
      "<sup class='rel up'><i class='rel down'><a class='rel down'/></i></sup>"
      "<a class='rel up'><a class='b'/></a><p class='rel up'/></d>");
  EXPECT_EQ(walked.lines,
            "d\n"
            // `top` moves the text down, and `bottom` up.
            " a: text raised; book raised\n"
            " a: text lowered; book lowered\n"
            " a: text raised; book raised\n"
            " a: text lowered; book lowered\n"
            // `top` decides where it is not `auto`, and a percentage counts as `auto`.
            " a: text lowered; book lowered\n"
            " a\n"
            " a\n"
            " a: text raised; book raised\n"
            " a: text raised; book raised\n"
            // Only `relative` moves the text, and `inherit` is the initial value.
            " a\n"
            " a\n"
            " a\n"
            " a\n"
            " sup: text raised; book raised lowered\n"
            " sub: text lowered; book raised lowered\n"
            // A move down brings raised text back to the baseline, and a move up lowered text.
            " sup: book raised\n"
            " sub: book lowered\n"
            " sup: text raised; book raised\n"
            "  i: text italic; book raised\n"
            "   a: text italic lowered; book raised lowered\n"
            // The move ends at a block, and moves no block's text.
            " a: text raised; book raised\n"
            "  a: display block\n"
            " p: display block\n");
  EXPECT_EQ(LeftOut(walked, StyleLeftOut::kInheritOfOwn), 3U);
}

TEST(StyleStack, ResolvesTheFontFamilyClassFromTheBookOrTheElementType) {
  EXPECT_EQ(Styles("family",
                   ".sans { font-family: Arial } .serif { font-family: Georgia, sans-serif } "
                   ".other { font-family: \"No Such Face\" } .same { font-family: inherit } "
                   ".init { font-family: initial }",
                   "<d><a class='sans'><a/><a class='serif'/><a class='init'/><code/><code class='same'/></a>"
                   "<a class='other'/><code/><kbd/><samp/><tt/><pre><b/></pre><listing/><xmp/><plaintext/>"
                   "<code class='serif'/><a class='same'/></d>"),
            "d\n"
            " a: family sans book\n"
            "  a: family sans book\n"
            "  a: family serif book\n"
            "  a: family unset book\n"
            // The element type's own kind of face wins over the element around it.
            "  code: family mono\n"
            "  code: family sans book\n"
            " a: family other book\n"
            " code: family mono\n"
            " kbd: family mono\n"
            " samp: family mono\n"
            " tt: family mono\n"
            " pre: family mono\n"
            "  b: family mono\n"
            " listing: family mono\n"
            " xmp: family mono\n"
            " plaintext: family mono\n"
            " code: family serif book\n"
            " a: family unset book\n");
}

TEST(StyleStack, UsesTheNearestDeclaredLanguagePreferringXmlLangOverLang) {
  const Walked walked = Walk("language", "",
                             "<html xml:lang='en-GB' lang='fr'><p lang='de'><i/><b xml:lang='de-CH'/><b lang='DE'/>"
                             "<b lang=''><i/></b></p><p/><p lang='EN-gb'/><p xml:lang='' lang='it'/></html>");
  EXPECT_EQ(walked.lines,
            "html: language en-GB\n"
            " p: language de\n"
            "  i: language de\n"
            "  b: language de-CH\n"
            // A tag in a different case is the same language, kept as it was first written.
            "  b: language de\n"
            // And an empty tag names no language.
            "  b\n"
            "   i\n"
            " p: language en-GB\n"
            " p: language en-GB\n"
            " p\n");
  EXPECT_EQ(walked.languages, (std::vector<std::string>{"en-GB", "de", "de-CH"}));
}

TEST(StyleStack, KeepsLanguageTagsUpToItsLimitsOnCountAndLengthAndCountsTheRest) {
  std::string document = "<d>";
  for (std::size_t i = 0; i < StyleStack::kMaxLanguages + 2; ++i) {
    document += "<p lang='l" + std::to_string(i) + "'/>";
  }
  const std::string longest(StyleStack::kMaxLanguageBytes, 'x');
  document += "<p lang='l0'><i lang='" + longest + "y'/></p></d>";
  Walked walked = Walk("language", "", document);
  EXPECT_EQ(walked.languages.size(), StyleStack::kMaxLanguages);
  EXPECT_EQ(walked.languages.back(), "l14");
  EXPECT_EQ(LeftOut(walked, StyleLeftOut::kLanguage), 3U);
  // An element whose language the stack does not keep has the language outside
  // it.
  EXPECT_NE(walked.lines.find(" p: language l14\n p\n p\n p: language l0\n  i: language l0\n"), std::string::npos)
      << walked.lines;

  // A tag of exactly the most bytes is kept.
  walked = Walk("language", "", "<p lang='" + longest + "'/>");
  EXPECT_EQ(walked.languages, std::vector<std::string>{longest});
  EXPECT_EQ(LeftOut(walked, StyleLeftOut::kLanguage), 0U);
  // And one a byte longer is not, though there is room for a language.
  walked = Walk("language", "", "<p lang='en'><i lang='" + longest + "y'/></p>");
  EXPECT_EQ(walked.languages, std::vector<std::string>{"en"});
  EXPECT_EQ(walked.lines, "p: language en\n i: language en\n");
  EXPECT_EQ(LeftOut(walked, StyleLeftOut::kLanguage), 1U);
}

TEST(StyleStack, AlignsABlocksLinesByTheBookTheAlignAttributeOrTheElementType) {
  EXPECT_EQ(Styles("align",
                   ".l { text-align: left } .r { text-align: right } .c { text-align: center } "
                   ".j { text-align: justify } .s { text-align: start } .e { text-align: end } "
                   ".same { text-align: inherit } .init { text-align: initial } .b { display: block }",
                   "<d><div class='j'><i/><div class='l'/><div class='same'/><div class='init'/><center/></div>"
                   "<div class='r'/><div class='c'/><div class='s'/><div class='e'/>"
                   "<center><p/><th/><p align='left'/></center><th/><caption/>"
                   "<div align='RIGHT'><p/><p align='justify'/><p align='middle'/><p align='center' class='l'/></div>"
                   "<table align='center'/><caption align='left'/><hr align='right'/><i align='center'/>"
                   "<i align='center' class='b'/></d>"),
            "d\n"
            " div: align justify book\n"
            "  i: align justify book\n"
            "  div: align left book\n"
            "  div: align justify book\n"
            "  div: align unset book\n"
            // The element type's alignment wins over the element around it.
            "  center: align center\n"
            " div: align right book\n"
            " div: align center book\n"
            " div: align start book\n"
            " div: align end book\n"
            " center: align center\n"
            "  p: align center\n"
            "  th: align center\n"
            "  p: align left book\n"
            " th: align center\n"
            " caption: align center\n"
            // `align`, in any letter case, counts as the book's; a value other than the four is ignored.
            " div: align right book\n"
            "  p: align right book\n"
            "  p: align justify book\n"
            "  p: align right book\n"
            // And a rule's value wins over the attribute's.
            "  p: align left book\n"
            // `align` aligns no lines on a table, a caption or a rule, nor on an inline element.
            " table\n"
            " caption: align center\n"
            " hr\n"
            " i\n"
            " i: align center book\n");
}

TEST(StyleStack, CentersAHeaderCellOnlyWhereTheElementAroundItHasTheInitialAlignment) {
  EXPECT_EQ(Styles("align",
                   ".l { text-align: left } .r { text-align: right } .j { text-align: justify } "
                   ".s { text-align: start } .init { text-align: initial }",
                   "<d><tr><th/></tr><tr class='s'><th/></tr><tr class='l'><th/><th class='r'/><th class='init'/></tr>"
                   "<tr align='right'><th/><th align='left'/></tr>"
                   "<table class='j'><tr><th/></tr><tr class='init'><th/></tr></table></d>"),
            "d\n"
            " tr\n"
            "  th: align center\n"
            // `start` is the initial value, whether or not the book declares it.
            " tr: align start book\n"
            "  th: align center\n"
            // Any other alignment around it is inherited, as it is by every other element.
            " tr: align left book\n"
            "  th: align left book\n"
            "  th: align right book\n"
            "  th: align unset book\n"
            " tr: align right book\n"
            "  th: align right book\n"
            "  th: align left book\n"
            " table: align justify book\n"
            "  tr: align justify book\n"
            "   th: align justify book\n"
            "  tr: align unset book\n"
            "   th: align center\n");
}

TEST(StyleStack, GivesNothingInsideATableTheFirstLineIndentAroundIt) {
  EXPECT_EQ(Styles("indent", ".i { text-indent: 2em } .same { text-indent: inherit } .one { text-indent: 1em }",
                   "<d class='i'><p/><table><tr><td/><td class='one'><p/></td></tr></table>"
                   "<table class='same'><tr/></table><table class='one'><tr/></table><tr/></d>"),
            "d: indent 2em book\n"
            " p: indent 2em book\n"
            " table\n"
            "  tr\n"
            "   td\n"
            "   td: indent 1em book\n"
            "    p: indent 1em book\n"
            // Unless the book gives the table one.
            " table: indent 2em book\n"
            "  tr: indent 2em book\n"
            " table: indent 1em book\n"
            "  tr: indent 1em book\n"
            // Only a `table` element: a row that is in none inherits.
            " tr: indent 2em book\n");
}

TEST(StyleStack, ResolvesAFirstLineIndentToAnAmountThatDescendantsInherit) {
  EXPECT_EQ(Styles("size indent",
                   ".i { text-indent: 1.5em; font-size: 2em } .big { font-size: 3em } "
                   ".neg { text-indent: -2em } .pc { text-indent: 5% } .px { text-indent: 12px } "
                   ".rem { text-indent: 1rem } .zero { text-indent: 0 } .same { text-indent: inherit } "
                   ".init { text-indent: initial } .mm { text-indent: 25.4mm }",
                   "<d><a class='i'><a class='big'/><a class='same'/><a class='zero'/><a class='init'/></a>"
                   "<a class='neg'/><a class='pc'/><a class='px'/><a class='rem'/><a class='same'/><a class='mm'/>"
                   "<a/></d>"),
            "d\n"
            // An em of the element's own size: 1.5 of twice the reader's.
            " a: size 2000 book; indent 3em book\n"
            // The elements inside inherit that amount, whatever their own size.
            "  a: size 6000 book; indent 3em book\n"
            "  a: size 2000 book; indent 3em book\n"
            "  a: size 2000 book; indent 0 book\n"
            "  a: size 2000 book; indent 0 book\n"
            " a: indent -2em book\n"
            " a: indent 5% book\n"
            " a: indent 12px book\n"
            " a: indent 1em book\n"
            " a: indent 0 book\n"
            " a: indent 96px book\n"
            " a\n");
}

TEST(StyleStack, ResolvesALineHeightToAMultipleOfTheFontSizeOrALength) {
  EXPECT_EQ(Styles("lines",
                   ".n { line-height: 1.5 } .em { line-height: 1.2em } .pc { line-height: 120% } "
                   ".px { line-height: 20px } .rem { line-height: 1.5rem } .normal { line-height: normal } "
                   ".same { line-height: inherit } .init { line-height: initial } .zero { line-height: 0 } "
                   ".huge { line-height: 99 }",
                   "<html><a class='n'><a/><a class='normal'/><a class='same'/><a class='init'/></a><a class='em'/>"
                   "<a class='pc'/><a class='px'><a/></a><a class='rem'/><a class='zero'/><a class='huge'/>"
                   "<a class='same'/></html>"),
            "html\n"
            " a: lines x1500 book\n"
            "  a: lines x1500 book\n"
            "  a: lines normal book\n"
            "  a: lines x1500 book\n"
            "  a: lines normal book\n"
            " a: lines x1200 book\n"
            " a: lines x1200 book\n"
            " a: lines 20px book\n"
            "  a: lines 20px book\n"
            " a: lines 1.5em book\n"
            " a: lines x0 book\n"
            " a: lines x65535 book\n"
            " a: lines normal book\n");
}

TEST(StyleStack, SetsAnItemsMarkerByItsListThenByTypeThenByTheBook) {
  EXPECT_EQ(
      Styles("marker",
             ".none { list-style-type: none } .roman { list-style: upper-roman inside } "
             ".same { list-style-type: inherit } .init { list-style-type: initial } .item { display: list-item }",
             "<d><ul><li/><ul><li/><ul><li/><ul><li/></ul></ul></ul><ol><li/></ol></ul><ol><li/><ul><li/></ul></ol>"
             "<menu><li/></menu><dir><li/></dir><li/>"
             "<ol type='a'><li/><li type='I'/><li type='x'/><li type='DISC'/></ol><ol type='A'><li/></ol>"
             "<ol type='i'><li/></ol><ol type='1'><li/></ol><ul type='Square'><li/></ul><ul type='a'><li/></ul>"
             "<ol class='none'><li/><li class='roman'/><li class='init'/><ol><li class='same'/></ol></ol>"
             "<ol type='a' class='roman'><li/></ol><p type='a' class='item'/><p type='a'/></d>"),
      "d\n"
      // A bulleted list's marker depends on how deeply it is nested among lists.
      " ul\n"
      "  li: marker disc\n"
      "  ul\n"
      "   li: marker circle\n"
      "   ul\n"
      "    li: marker square\n"
      "    ul\n"
      "     li: marker square\n"
      "  ol\n"
      "   li: marker decimal\n"
      " ol\n"
      "  li: marker decimal\n"
      "  ul\n"
      "   li: marker circle\n"
      " menu\n"
      "  li: marker disc\n"
      " dir\n"
      "  li: marker disc\n"
      // An item in no list has a disc.
      " li: marker disc\n"
      // `type`, on the list or the item, counts as the book's: a numbered list's letters are case-sensitive, and a
      // bullet's name is not.
      " ol\n"
      "  li: marker lower-alpha book\n"
      "  li: marker upper-roman book\n"
      "  li: marker lower-alpha book\n"
      "  li: marker disc book\n"
      " ol\n"
      "  li: marker upper-alpha book\n"
      " ol\n"
      "  li: marker lower-roman book\n"
      " ol\n"
      "  li: marker decimal book\n"
      " ul\n"
      "  li: marker square book\n"
      " ul\n"
      "  li: marker lower-alpha book\n"
      // What a rule declares passes to the items, until a nested list starts over.
      " ol\n"
      "  li: marker none book\n"
      "  li: marker upper-roman book\n"
      "  li: marker disc book\n"
      "  ol\n"
      "   li: marker decimal book\n"
      // And it wins over `type`.
      " ol\n"
      "  li: marker upper-roman book\n"
      " p: marker lower-alpha book\n"
      " p\n");
}

TEST(StyleStack, ReportsEveryListStyleTypeKeywordTheBookDeclares) {
  EXPECT_EQ(Styles("marker",
                   ".a { list-style-type: disc } .b { list-style-type: circle } .c { list-style-type: square } "
                   ".d { list-style-type: decimal } .e { list-style-type: decimal-leading-zero } "
                   ".f { list-style-type: lower-alpha } .g { list-style-type: upper-alpha } "
                   ".h { list-style-type: lower-roman } .i { list-style-type: upper-roman } "
                   ".j { list-style-type: lower-latin } .k { list-style-type: upper-latin } "
                   ".l { list-style-type: none }",
                   "<ol><li class='a'/><li class='b'/><li class='c'/><li class='d'/><li class='e'/><li class='f'/>"
                   "<li class='g'/><li class='h'/><li class='i'/><li class='j'/><li class='k'/><li class='l'/></ol>"),
            "ol\n"
            " li: marker disc book\n"
            " li: marker circle book\n"
            " li: marker square book\n"
            " li: marker decimal book\n"
            " li: marker decimal-leading-zero book\n"
            " li: marker lower-alpha book\n"
            " li: marker upper-alpha book\n"
            " li: marker lower-roman book\n"
            " li: marker upper-roman book\n"
            " li: marker lower-alpha book\n"
            " li: marker upper-alpha book\n"
            " li: marker none book\n");
}

TEST(StyleStack, SetsRightToLeftTextAndPreservedWhiteSpaceWhereTheDocumentDeclares) {
  EXPECT_EQ(Styles("direction spaces", "",
                   "<d><p dir='rtl'><i/><b dir='LTR'><i/></b><b dir='auto'/></p><p dir='ltr'/><pre><i/></pre>"
                   "<listing/><xmp/><plaintext/><code/></d>"),
            "d\n"
            " p: direction right-to-left\n"
            "  i: direction right-to-left\n"
            "  b\n"
            "   i\n"
            // A value that is neither leaves the direction unchanged.
            "  b: direction right-to-left\n"
            " p\n"
            " pre: spaces as written\n"
            "  i: spaces as written\n"
            " listing: spaces as written\n"
            " xmp: spaces as written\n"
            " plaintext: spaces as written\n"
            " code\n");
}

TEST(StyleStack, KeepsWhiteSpaceOrLineEndsAsTheBooksWhiteSpaceDeclares) {
  // `pre-wrap` and `break-spaces` keep white space as `pre` does, and
  // `pre-line` keeps only line ends; children inherit what their parent keeps.
  EXPECT_EQ(Styles("spaces",
                   ".pw { white-space: pre-wrap } .bs { white-space: break-spaces } .pl { white-space: pre-line } "
                   ".n { white-space: normal } .i { white-space: inherit } .x { white-space: initial } "
                   ".nw { white-space: nowrap } .pre { white-space: pre }",
                   "<d><p class='pw'><i/><b class='pl'><i/><u class='i'/></b></p><p class='bs'/><p class='pre'/>"
                   "<pre class='n'><i/><b class='i'/></pre><pre class='x'/><pre class='pl'/><pre class='nw'/>"
                   "<p class='pl'><i class='n'/><b class='pw'/></p></d>"),
            "d\n"
            " p: spaces as written\n"
            "  i: spaces as written\n"
            "  b: spaces line ends as written\n"
            "   i: spaces line ends as written\n"
            "   u: spaces line ends as written\n"
            " p: spaces as written\n"
            " p: spaces as written\n"
            // A `pre` keeps white space until the book declares otherwise.
            " pre\n"
            "  i\n"
            "  b\n"
            " pre\n"
            " pre: spaces line ends as written\n"
            " pre\n"
            " p: spaces line ends as written\n"
            "  i\n"
            "  b: spaces as written\n");
}

TEST(StyleStack, CasesLettersAsTheBooksTextTransformDeclaresAndChildrenInheritIt) {
  EXPECT_EQ(Styles("text transform letter",
                   ".u { text-transform: uppercase; font-weight: bold } .l { text-transform: lowercase } "
                   ".c { text-transform: capitalize } .n { text-transform: none } .i { text-transform: inherit } "
                   ".x { text-transform: initial } .f::first-letter { text-transform: lowercase } "
                   ".g::first-letter { font-weight: bold }",
                   "<d><p class='u'><i/><span class='l'><span class='i'/></span><span class='n'/><span class='x'/></p>"
                   "<p class='c g'><span/></p><p class='c f'/></d>"),
            "d\n"
            " p: text bold; transform uppercase\n"
            "  i: text bold italic; transform uppercase\n"
            "  span: text bold; transform lowercase\n"
            "   span: text bold; transform lowercase\n"
            "  span: text bold\n"
            "  span: text bold\n"
            // A first letter has the transform of its element until its own
            // rule declares another.
            " p: transform capitalize; letter set, text bold, book bold, transform capitalize\n"
            "  span: transform capitalize\n"
            " p: transform capitalize; letter set, transform lowercase\n");
}

TEST(StyleStack, SpacesLettersByAnAmountThatChildrenInheritWhateverTheirOwnSize) {
  // An em is of the element's own size, whichever of the two its rule declares
  // first, and what the elements inside inherit is the amount. A pixel is a
  // sixteenth of the reader's size, and a rem is of the root's size.
  EXPECT_EQ(
      Styles("text spacing letter",
             "d { font-size: 1.5em } .e { letter-spacing: 0.1em; font-size: 2em } .s { font-size: 0.5em } "
             ".p { letter-spacing: 2px } .t { letter-spacing: -0.04em } .r { letter-spacing: 0.2rem; font-size: 2em } "
             ".n { letter-spacing: normal } .i { letter-spacing: inherit } .x { letter-spacing: initial }",
             "<d><p class='e'><i class='s'/><b class='i s'/><span class='n'/><span class='x'/></p>"
             "<p class='p'/><p class='t'/><p class='r'/></d>"),
      "d\n"
      " p: spacing 300\n"
      "  i: text italic; spacing 300\n"
      "  b: text bold; spacing 300\n"
      "  span\n"
      "  span\n"
      " p: spacing 125\n"
      " p: spacing -60\n"
      " p: spacing 300\n");
  // A first letter has its element's amount until its own rule declares
  // another. An amount too large for the record is the largest that fits.
  EXPECT_EQ(Styles("spacing letter",
                   "p { letter-spacing: 0.1em } .a::first-letter { font-size: 3em } "
                   ".b::first-letter { font-size: 3em; letter-spacing: 0.1em } .w { letter-spacing: 999em } "
                   ".c { letter-spacing: -999em }",
                   "<d><p class='a'/><p class='b'/><p class='w'/><p class='c'/></d>"),
            "d\n"
            " p: spacing 100; letter set, size 3000 book, spacing 100\n"
            " p: spacing 100; letter set, size 3000 book, spacing 300\n"
            " p: spacing 32767\n"
            " p: spacing -32768\n");
}

TEST(StyleStack, CollapsesTheWhiteSpaceOfNowrapAndCountsIt) {
  // A page is too narrow for lines that do not wrap: `nowrap` collapses white
  // space as `normal` does, and its lines wrap.
  const Walked walked = Walk("spaces", ".nw { white-space: nowrap } .pw { white-space: pre-wrap }",
                             "<d><p class='nw'><i/><b class='pw'/></p><pre class='nw'/><i class='nw'/></d>");
  EXPECT_EQ(walked.lines,
            "d\n"
            " p\n"
            "  i\n"
            "  b: spaces as written\n"
            " pre\n"
            " i\n");
  EXPECT_EQ(LeftOut(walked, StyleLeftOut::kNowrap), 3U);
  EXPECT_EQ(LeftOut(Walk("", "", "<pre/>"), StyleLeftOut::kNowrap), 0U);
}

TEST(StyleStack, SetsEachElementTypesDefaultMarginsAndPadding) {
  EXPECT_EQ(Styles("margin padding", "",
                   "<d><p/><blockquote/><figure/><dl><dt/><dd><ul/><dl/></dd></dl><pre/><hr/>"
                   "<ul><li/><ul/><ol/><dl/></ul><ol/><menu/>"
                   "<dir/><h1/><h2/><h3/><h4/><h5/><h6/><div/><table/><td/><address/></d>"),
            "d\n"
            " p: margin 1em 0 1em 0\n"
            " blockquote: margin 1em 40px 1em 40px\n"
            " figure: margin 1em 40px 1em 40px\n"
            " dl: margin 1em 0 1em 0\n"
            "  dt\n"
            "  dd: margin 0 0 0 40px\n"
            "   ul: padding 0 0 0 40px\n"
            "   dl\n"
            " pre: margin 1em 0 1em 0\n"
            " hr: margin 0.5em 0 0.5em 0\n"
            " ul: margin 1em 0 1em 0; padding 0 0 0 40px\n"
            "  li\n"
            // A list inside a list has no space above or below, including a list of terms.
            "  ul: padding 0 0 0 40px\n"
            "  ol: padding 0 0 0 40px\n"
            "  dl\n"
            " ol: margin 1em 0 1em 0; padding 0 0 0 40px\n"
            " menu: margin 1em 0 1em 0; padding 0 0 0 40px\n"
            " dir: margin 1em 0 1em 0; padding 0 0 0 40px\n"
            // A heading's ems are relative to its own size: 0.67 of twice the reader's, and so on.
            " h1: margin 1.34375em 0 1.34375em 0\n"
            " h2: margin 1.25em 0 1.25em 0\n"
            " h3: margin 1.171875em 0 1.171875em 0\n"
            " h4: margin 1.328125em 0 1.328125em 0\n"
            " h5: margin 1.390625em 0 1.390625em 0\n"
            " h6: margin 1.5625em 0 1.5625em 0\n"
            " div\n"
            " table\n"
            " td\n"
            " address\n");
}

TEST(StyleStack, ResolvesTheBooksMarginsAndPaddingAgainstTheElementsOwnSize) {
  const Walked walked =
      Walk("margin padding",
           ".a { margin: 1em 2px 3% 0 } .b { font-size: 2em; margin: 1em; padding: 0.5em 1rem } "
           ".neg { margin: -1.5em 0 0 -10px } .auto { margin: 0 auto } .left { margin-left: auto } "
           ".init { margin: initial; padding: initial } .same { margin: inherit; padding-top: inherit } "
           ".in { margin-left: 1in; padding-left: 2.54cm } .most { margin-top: 99999px; margin-left: -99999px } "
           ".half { margin-top: 0.008em; padding-top: 0.063px; margin-left: 0.5% } "
           ".under { margin-top: 0.007em; padding-top: 0.062px }",
           "<html><p class='a'/><p class='b'/><p class='neg'/><p class='auto'/><p class='left'/><p class='init'/>"
           "<blockquote class='same'/><i class='a'/><p class='in'/><p class='most'/><i class='half'/><i class='under'/>"
           "</html>");
  EXPECT_EQ(walked.lines,
            "html\n"
            " p: margin 1em* 2px* 3%* 0*\n"
            // An em is relative to the element's own size, and a rem to the document's.
            " p: margin 2em* 2em* 2em* 2em*; padding 1em* 1em* 1em* 1em*\n"
            " p: margin -1.5em* 0* 0* -10px*\n"
            " p: margin 0* auto* 0* auto*\n"
            " p: margin 1em 0 1em auto*\n"
            " p: margin 0* 0* 0* 0*; padding 0* 0* 0* 0*\n"
            // `inherit` for a property that is not inherited counts as no declaration: the element type's.
            " blockquote: margin 1em 40px 1em 40px\n"
            // An inline element has them as declared, for the code that lays it out to use or ignore.
            " i: margin 1em* 2px* 3%* 0*\n"
            " p: margin 1em 0 1em 96px*; padding 0 0 0 96px*\n"
            // The stack clamps each amount to what sixteen bits hold.
            " p: margin 4095.875px* 0 1em -4096px*\n"
            // And rounds it to the nearest unit that it stores, a 64th of an em or of a percent and an 8th of a pixel:
            // just over half a unit rounds to one, and just under rounds to zero.
            " i: margin 0.015625em* 0 0 0.5%*; padding 0.125px* 0 0 0\n"
            " i: margin 0* 0 0 0; padding 0* 0 0 0\n");
  EXPECT_EQ(LeftOut(walked, StyleLeftOut::kInheritOfOwn), 5U);
}

TEST(StyleStack, LeavesOutAndCountsTheMarginsAndPaddingOfThePage) {
  const Walked walked = Walk("margin padding",
                             "html { margin: 1em; padding: 0 } body { margin: 0 5% 2em; padding-left: 10px } "
                             "div { margin: 5% }",
                             "<html><body><div/></body></html>");
  EXPECT_EQ(walked.lines, "html\n body\n  div: margin 5%* 5%* 5%* 5%*\n");
  // Four sides of `html`'s margin, the three sides of `body`'s that are not zero, and one padding.
  EXPECT_EQ(LeftOut(walked, StyleLeftOut::kPageMargin), 8U);
  // A page that sets them all to zero leaves nothing out.
  EXPECT_EQ(
      LeftOut(Walk("", "html, body { margin: 0; padding: 0 }", "<html><body/></html>"), StyleLeftOut::kPageMargin), 0U);
}

TEST(StyleStack, ReportsAWidthAHeightAndTheSideAnElementFloatsTo) {
  const Walked walked =
      Walk("width height float",
           ".w { width: 75%; height: 2em; font-size: 2em } .a { width: auto; height: auto } .l { float: left } "
           ".r { float: right } .n { float: none } .same { width: inherit; height: inherit; float: inherit } "
           ".zero { width: 0 }",
           "<d><p class='w'/><p class='a'/><i class='l'/><p class='r'/><i class='n'/><p class='same'/><i "
           "class='zero'/></d>");
  EXPECT_EQ(walked.lines,
            "d\n"
            " p: width 75%; height 4em\n"
            " p\n"
            " i: float left\n"
            " p: float right\n"
            " i\n"
            " p\n"
            " i: width 0\n");
  EXPECT_EQ(LeftOut(walked, StyleLeftOut::kInheritOfOwn), 3U);
}

TEST(StyleStack, ReportsALineAlongATopOrBottomWhoseBorderShows) {
  const Walked walked = Walk(
      "border",
      ".none { border: none } .top { border: none; border-top: 1px solid } .zero { border-width: 0 } "
      ".under { border-bottom: 2px dotted } .hidden { border-style: hidden } .same { border: inherit } "
      ".start { border-top-style: initial } .medium { border-top-width: initial } .thin { border-bottom: 0.1em solid }",
      "<d><hr/><p/><hr class='none'/><hr class='top'/><hr class='zero'/><p class='under'/><hr class='hidden'/>"
      "<hr class='same'/><hr class='start'/><hr class='medium'/><p class='thin'/><i class='top'/></d>");
  // An `hr` has a line all around by HTML's default, until the book removes it;
  // no other element has one until the book declares one.
  EXPECT_EQ(walked.lines,
            "d\n"
            " hr: border top bottom\n"
            " p\n"
            " hr: border no-top* no-bottom*\n"
            " hr: border top* no-bottom*\n"
            " hr: border no-top* no-bottom*\n"
            " p: border bottom*\n"
            " hr: border no-top* no-bottom*\n"
            " hr: border top bottom\n"
            " hr: border no-top* bottom\n"
            " hr: border top* bottom\n"
            " p: border bottom*\n"
            " i: border top* no-bottom*\n");
  // A border is not inherited: the stack treats `inherit` as no declaration,
  // and counts it.
  EXPECT_EQ(LeftOut(walked, StyleLeftOut::kInheritOfOwn), 4U);
}

TEST(StyleStack, HidesTextAndPicturesByVisibilityUntilAnElementInsideIsVisible) {
  EXPECT_EQ(Styles("hidden shows",
                   ".h { visibility: hidden } .c { visibility: collapse } .v { visibility: visible } "
                   ".i { visibility: initial } .same { visibility: inherit }",
                   "<d><a class='h'><b><i/><i class='v'><u/><u class='c'/></i></b><b class='i'/><b class='same'/></a>"
                   "<a class='c'/><a class='v'/><a class='same'/></d>"),
            "d\n"
            " a: hidden invisible; shows nothing\n"
            "  b: hidden invisible; shows nothing\n"
            "   i: hidden invisible; shows nothing\n"
            "   i\n"
            "    u\n"
            "    u: hidden invisible; shows nothing\n"
            "  b\n"
            "  b: hidden invisible; shows nothing\n"
            " a: hidden invisible; shows nothing\n"
            " a\n"
            " a\n");
}

TEST(StyleStack, HidesEverythingInsideAnElementOfOpacityZero) {
  const Walked walked = Walk("hidden shows",
                             ".z { opacity: 0 } .o { opacity: 1; visibility: visible } .h { opacity: 0.5 } "
                             ".same { opacity: inherit } .i { opacity: initial } .n { visibility: hidden }",
                             "<d><a class='z'><b class='o'><i class='i'/><i class='n'/></b></a><a class='h'/>"
                             "<a class='z'><b class='same'/></a><a class='same'/><a class='i'/></d>");
  EXPECT_EQ(walked.lines,
            "d\n"
            " a: hidden transparent; shows nothing\n"
            "  b: hidden transparent; shows nothing\n"
            "   i: hidden transparent; shows nothing\n"
            "   i: hidden invisible transparent; shows nothing\n"
            " a\n"
            " a: hidden transparent; shows nothing\n"
            "  b: hidden transparent; shows nothing\n"
            " a\n"
            " a\n");
  // An element does not inherit its opacity: the stack counts `inherit`, which
  // changes nothing here.
  EXPECT_EQ(LeftOut(walked, StyleLeftOut::kInheritOfOwn), 2U);
}

TEST(StyleStack, ShowsPicturesButNoTextWhereTheFontSizeIsZero) {
  EXPECT_EQ(Styles("size shows",
                   ".z { font-size: 0 } .e { font-size: 2em } .p { font-size: 50% } .px { font-size: 8px } "
                   ".s { font-size: small } .tiny { font-size: 0.001px }",
                   "<d><a class='z'><b/><b class='e'/><b class='p'/><b class='px'><i/></b><b class='s'/></a>"
                   "<a class='tiny'/></d>"),
            "d\n"
            " a: size 0 book; shows pictures\n"
            "  b: size 0 book; shows pictures\n"
            "  b: size 0 book; shows pictures\n"
            "  b: size 0 book; shows pictures\n"
            "  b: size 500 book\n"
            "   i: size 500 book\n"
            "  b: size 813 book\n"
            // Less than half a thousandth of the reader's size is a size of zero.
            " a: size 0 book; shows pictures\n");
}

TEST(StyleStack, GeneratesNoMarkAndNoLineForAHiddenElement) {
  // Each hidden quotation still counts toward how deeply quotations are nested.
  EXPECT_EQ(
      Styles("before after border",
             ".h { visibility: hidden } .z { font-size: 0 } .v { visibility: visible } hr.b { border: 1px solid } "
             "p.b { border-top: 1px solid } .n { border: none }",
             "<d><q class='h'><q/><q class='v'/><hr/><hr class='v'/></q><q class='z'/>"
             "<hr class='h b'/><p class='h b'/><hr class='h n'/><p class='h'/><hr class='z'/></d>"),
      "d\n"
      " q: before no-open-quote; after no-close-quote\n"
      "  q: before no-open-quote; after no-close-quote\n"
      "  q: before open-quote; after close-quote\n"
      "  hr: border no-top* no-bottom*\n"
      "  hr: border top bottom\n"
      " q: before no-open-quote; after no-close-quote\n"
      " hr: border no-top* no-bottom*\n"
      " p: border no-top*\n"
      " hr: border no-top* no-bottom*\n"
      " p\n"
      " hr: border top bottom\n");
}

TEST(StyleStack, ReportsPageBreaksAndKeepsAHeadingWithWhatFollows) {
  const Walked walked =
      Walk("breaks",
           ".bb { page-break-before: always } .ba { page-break-after: always } .ka { break-after: avoid } "
           ".ki { break-inside: avoid } .ab { break-before: avoid } .auto { break-before: auto; break-after: auto; "
           "break-inside: auto } .same { break-before: inherit; break-after: inherit; break-inside: inherit } "
           ".left { page-break-before: left }",
           "<d><p class='bb'/><p class='ba'/><p class='ka'/><p class='ki'/><p class='ab'/><p class='auto'/><h1/>"
           "<h2 class='auto'/><h3 class='ba'/><h4 class='ka'/><h5 class='same'/><p class='same'/><p class='left'/>"
           "<p class='bb ba ki'/></d>");
  EXPECT_EQ(walked.lines,
            "d\n"
            " p: breaks before\n"
            " p: breaks after not-with-next*\n"
            " p: breaks keep-with-next*\n"
            " p: breaks keep-together\n"
            " p: breaks keep-with-previous\n"
            " p: breaks not-with-next*\n"
            // A heading is kept with what follows it, because it is a heading.
            " h1: breaks keep-with-next\n"
            // Unless the book declares otherwise.
            " h2: breaks not-with-next*\n"
            " h3: breaks after not-with-next*\n"
            " h4: breaks keep-with-next*\n"
            " h5: breaks keep-with-next\n"
            " p\n"
            " p: breaks before\n"
            " p: breaks before after not-with-next* keep-together\n");
  EXPECT_EQ(LeftOut(walked, StyleLeftOut::kInheritOfOwn), 6U);
}

TEST(StyleStack, StylesAFirstLetterAsItsElementsTextThenByItsOwnRule) {
  EXPECT_EQ(Styles("size text letter",
                   "p { font-size: 2em; font-style: italic } p.drop::first-letter { float: left; font-size: 3em; "
                   "font-weight: bold; font-family: Georgia; line-height: 1 } "
                   "p.plain::first-letter { font-variant: small-caps; font-style: normal } "
                   "p.right::first-letter { float: right; font-size: inherit; vertical-align: super } "
                   "p.none::first-letter { float: none; text-decoration: underline; font-size: 1rem }",
                   "<html><p class='drop'><i/></p><p class='plain'/><p class='right'/><p class='none'/><p/></html>"),
            "html\n"
            // Three times its element's size, and its element's slant with it.
            " p: size 2000 book; text italic; letter floated, size 6000 book, text bold italic, book bold italic, "
            "family serif book\n"
            // The first letter's style belongs to the element alone, not to the elements inside it.
            "  i: size 2000 book; text italic\n"
            " p: size 2000 book; text italic; letter set, size 2000 book, text small-caps, book italic small-caps "
            "oldstyle-nums\n"
            " p: size 2000 book; text italic; letter floated, size 2000 book, text italic raised, "
            "book italic raised lowered\n"
            " p: size 2000 book; text italic; letter set, size 1000 book, text italic underline, "
            "book italic underline\n"
            " p: size 2000 book; text italic\n");
}

TEST(StyleStack, GeneratesQuotesAroundAQuotationUntilTheBooksRulesSayOtherwise) {
  // A `q`, in any case and inside another.
  EXPECT_EQ(Styles("before after quotes", "", "<p><q/><Q><q/></Q></p>"),
            "p\n"
            " q: before open-quote; after close-quote\n"
            " Q: before open-quote; after close-quote\n"
            "  q: before open-quote; after close-quote\n");
  // Rules that generate nothing, that generate quotes for another element,
  // that hide the marks or show them again, and one that inherits.
  const Walked walked = Walk("before after quotes",
                             "q.n::before, q.n::after { content: none } q.e::before, q.e::after { content: '' } "
                             "q.n2::before { content: normal } "
                             "p::before { content: open-quote } p::after { content: no-close-quote } "
                             "b::before { content: no-open-quote } b::after { content: close-quote } "
                             "div { quotes: none } span { quotes: auto } i { quotes: initial } "
                             "q.i::after { content: inherit }",
                             "<div><p><q class='n'/><q class='e'/><q class='n2'/><span><q class='i'/><b/></span>"
                             "<i/></p></div>");
  EXPECT_EQ(walked.lines,
            "div: quotes none\n"
            " p: before open-quote; after no-close-quote; quotes none\n"
            "  q: quotes none\n"
            "  q: quotes none\n"
            "  q: after close-quote; quotes none\n"
            "  span\n"
            "   q: before open-quote; after close-quote\n"
            "   b: before no-open-quote; after close-quote\n"
            "  i\n");
  // `inherit` keeps what the element generates without the rule.
  EXPECT_EQ(LeftOut(walked, StyleLeftOut::kInheritOfOwn), 1U);
}

TEST(StyleStack, GeneratesNothingForAnElementThatIsNothingOrTooDeepToKeep) {
  EXPECT_EQ(Styles("before after", "span { display: none }", "<p><q hidden=''/><span><q/></span><q/></p>"),
            "p\n q\n span\n  q\n q: before open-quote; after close-quote\n");
  // An element that is not shown generates nothing at its end either, even
  // inside a quotation, and nor does anything inside it.
  EXPECT_EQ(Walk("before after", "span { display: none }", "<q><span><q/></span></q>").lines,
            "q: before open-quote; after close-quote\n span\n  q\n");
  // The stack keeps two elements, and the third generates nothing; the walk
  // checks that the stack recalls what each kept element generates at its end.
  EXPECT_EQ(Walk("before after", "", "<q><q><q/></q></q>", 2).lines,
            "q: before open-quote; after close-quote\n"
            " q: before open-quote; after close-quote\n"
            "  q\n");
  EXPECT_EQ(Walk("before after", "", "<q/>", 0).lines, "q\n");
}

TEST(StyleStack, DistinguishesWhatTheBookDeclaresFromWhatTheElementTypeSets) {
  // The same values from the element type alone, from the book alone, and from
  // the book over the element type.
  EXPECT_EQ(Styles("",
                   "h1.x { font-size: 2em; font-weight: bold; margin: 0.67em 0; text-align: center; "
                   "break-after: avoid } p.x { margin: 1em 0; text-indent: 0; line-height: normal } "
                   "code.x { font-family: monospace } li.x { list-style-type: disc }",
                   "<d><h1/><h1 class='x'/><p/><p class='x'/><code/><code class='x'/><li/><li class='x'/></d>"),
            "d\n"
            " h1: display block; size 2000; text bold; margin 1.34375em 0 1.34375em 0; breaks keep-with-next\n"
            " h1: display block; size 2000 book; text bold; book bold; align center book; "
            "margin 1.34375em* 0* 1.34375em* 0*; breaks keep-with-next*\n"
            " p: display block; margin 1em 0 1em 0\n"
            " p: display block; indent 0 book; lines normal book; margin 1em* 0* 1em* 0*\n"
            " code: family mono\n"
            " code: family mono book\n"
            " li: display list-item; marker disc\n"
            " li: display list-item; marker disc book\n");
}

TEST(StyleStack, TreatsAnElementDeeperThanItKeepsAsAChildOfTheDeepestKept) {
  const std::string_view sheet = "a { font-size: 2em } q { font-style: italic } c { display: none }";
  const std::string_view document = "<a><q><a><a><i/><c><u><u/></u><b/></c><u/></a><a/></a><a/></q><q/></a>";
  // With room for all of them.
  EXPECT_EQ(Walk("display size text", sheet, document).lines,
            "a: size 2000 book\n"
            " q: size 2000 book; text italic\n"
            "  a: size 4000 book; text italic\n"
            "   a: size 8000 book; text italic\n"
            "    i: size 8000 book; text italic\n"
            "    c: display none\n"
            "     u: display none\n"
            "      u: display none\n"
            "     b: display none\n"
            "    u: size 8000 book; text italic underline\n"
            "   a: size 8000 book; text italic\n"
            "  a: size 4000 book; text italic\n"
            " q: size 2000 book; text italic\n");
  // With room for two: the stack treats a deeper element as if it were directly
  // inside the second, and a hidden element still hides everything inside it
  // until it closes.
  const Walked two = Walk("display size text", sheet, document, 2);
  EXPECT_EQ(two.lines,
            "a: size 2000 book\n"
            " q: size 2000 book; text italic\n"
            "  a: size 4000 book; text italic\n"
            "   a: size 4000 book; text italic\n"
            "    i: size 2000 book; text italic\n"
            "    c: display none\n"
            "     u: display none\n"
            "      u: display none\n"
            "     b: display none\n"
            "    u: size 2000 book; text italic underline\n"
            "   a: size 4000 book; text italic\n"
            "  a: size 4000 book; text italic\n"
            " q: size 2000 book; text italic\n");
  // Ten of its thirteen elements are deeper than the second.
  EXPECT_EQ(LeftOut(two, StyleLeftOut::kTooDeep), 10U);
  EXPECT_EQ(LeftOut(Walk("", sheet, document), StyleLeftOut::kTooDeep), 0U);
}

TEST(StyleStack, WithNoMemoryTreatsEveryElementAsHavingNoParent) {
  std::array<std::uint8_t, StyleStack::kLanguagesBytes + StyleStack::kLevelBytes - 1> memory{};
  StyleStack stack(memory);
  EXPECT_EQ(stack.Levels(), 0U);
  stack.Begin();
  const bn::epub::CssStyle nothing;
  const std::array<const char*, 3> pairs = {"lang", "en", nullptr};
  ElementStyle said;
  stack.Open("b", bn::epub::XmlAttributes(pairs.data()), nothing, nothing, said);
  EXPECT_EQ(said.text.bits, bn::epub::kTextBold);
  // The stack keeps no language, and counts it.
  EXPECT_EQ(said.text.language, 0);
  EXPECT_EQ(stack.Languages(), 0U);
  EXPECT_EQ(stack.Language(1), "");
  EXPECT_EQ(stack.Language(0), "");
  stack.Open("i", bn::epub::XmlAttributes(nullptr), nothing, nothing, said);
  EXPECT_EQ(said.text.bits, bn::epub::kTextItalic) << "not bold: the stack did not keep the parent";
  EXPECT_EQ(stack.Depth(), 2U);
  EXPECT_EQ(stack.LeftOut(StyleLeftOut::kTooDeep), 2U);
  EXPECT_EQ(stack.LeftOut(StyleLeftOut::kLanguage), 1U);
  stack.Close();
  stack.Close();
  EXPECT_EQ(stack.Depth(), 0U);

  // With memory for exactly one element, the stack keeps one.
  std::array<std::uint8_t, StyleStack::kLanguagesBytes + StyleStack::kLevelBytes> enough{};
  StyleStack one(enough);
  EXPECT_EQ(one.Levels(), 1U);
  StyleStack none(std::span<std::uint8_t>{});
  EXPECT_EQ(none.Levels(), 0U);
}

TEST(StyleStack, ResetsEverythingWhenADocumentBegins) {
  std::vector<std::uint8_t> memory(StyleStack::kLanguagesBytes + (4 * StyleStack::kLevelBytes));
  StyleStack stack(memory);
  stack.Begin();
  const bn::epub::CssStyle sized = StyleSetting(bn::epub::CssProperty::kFontSize, 2000, bn::epub::CssUnit::kEm);
  const bn::epub::CssStyle inherits = StyleSetting(bn::epub::CssProperty::kDisplay, bn::epub::CssKeyword::kInherit);
  const bn::epub::CssStyle nothing;
  const std::array<const char*, 3> pairs = {"lang", "en", nullptr};
  ElementStyle said;
  stack.Open("html", bn::epub::XmlAttributes(pairs.data()), sized, nothing, said);
  stack.Open("b", bn::epub::XmlAttributes(nullptr), inherits, nothing, said);
  EXPECT_EQ(said.text.size, 2000);
  EXPECT_EQ(stack.Languages(), 1U);
  EXPECT_EQ(stack.LeftOut(StyleLeftOut::kInheritOfOwn), 1U);
  // And a hidden element deeper than the stack keeps.
  const bn::epub::CssStyle gone = StyleSetting(bn::epub::CssProperty::kDisplay, bn::epub::CssKeyword::kNone);
  stack.Open("i", bn::epub::XmlAttributes(nullptr), nothing, nothing, said);
  stack.Open("u", bn::epub::XmlAttributes(nullptr), nothing, nothing, said);
  stack.Open("s", bn::epub::XmlAttributes(nullptr), gone, nothing, said);
  stack.Open("b", bn::epub::XmlAttributes(nullptr), nothing, nothing, said);
  EXPECT_EQ(said.display, StyleDisplay::kNone);
  EXPECT_EQ(stack.Depth(), 6U);

  // Another document, with those elements still open.
  stack.Begin();
  EXPECT_EQ(stack.Depth(), 0U);
  EXPECT_EQ(stack.Languages(), 0U);
  EXPECT_EQ(stack.LeftOut(StyleLeftOut::kInheritOfOwn), 0U);
  // A rem is relative to the reader's size again, not to the last document's.
  const bn::epub::CssStyle rem = StyleSetting(bn::epub::CssProperty::kFontSize, 1500, bn::epub::CssUnit::kRem);
  stack.Open("p", bn::epub::XmlAttributes(nullptr), rem, nothing, said);
  EXPECT_EQ(said.display, StyleDisplay::kBlock);
  EXPECT_EQ(said.text.size, 1500);
  EXPECT_EQ(said.text.bits, 0);
  EXPECT_EQ(said.text.language, 0);
}

TEST(StyleStack, ResolvesAnOutermostElementsRemAgainstTheReadersSize) {
  std::vector<std::uint8_t> memory(StyleStack::kLanguagesBytes + (4 * StyleStack::kLevelBytes));
  StyleStack stack(memory);
  stack.Begin();
  const bn::epub::CssStyle twice = StyleSetting(bn::epub::CssProperty::kFontSize, 2000, bn::epub::CssUnit::kEm);
  const bn::epub::CssStyle rem = StyleSetting(bn::epub::CssProperty::kFontSize, 1500, bn::epub::CssUnit::kRem);
  const bn::epub::CssStyle nothing;
  ElementStyle said;
  stack.Open("a", bn::epub::XmlAttributes(nullptr), twice, nothing, said);
  stack.Open("a", bn::epub::XmlAttributes(nullptr), rem, nothing, said);
  EXPECT_EQ(said.text.size, 3000);
  stack.Close();
  stack.Close();
  // The same holds whatever style an earlier outermost element computed.
  stack.Open("a", bn::epub::XmlAttributes(nullptr), rem, nothing, said);
  EXPECT_EQ(said.text.size, 1500);
  stack.Open("a", bn::epub::XmlAttributes(nullptr), rem, nothing, said);
  EXPECT_EQ(said.text.size, 2250);
}

TEST(StyleStack, LoopsOnceOverAnElementsAttributesAndTheLanguagesItKeeps) {
  std::vector<std::uint8_t> memory(StyleStack::kLanguagesBytes + (4 * StyleStack::kLevelBytes));
  StyleStack stack(memory);
  stack.Begin();
  const bn::epub::CssStyle nothing;
  ElementStyle said;
  const auto open = [&](std::string_view name, std::vector<const char*> pairs) {
    pairs.push_back(nullptr);
    stack.Open(name, bn::epub::XmlAttributes(pairs.data()), nothing, nothing, said);
    return stack.Work();
  };
  EXPECT_EQ(open("div", {}), 0U);
  // Three attributes, and no language kept yet to compare the tag with.
  EXPECT_EQ(open("p", {"id", "a", "lang", "en", "class", "b"}), 3U);
  // One attribute, and the one language that the stack keeps; then the stack
  // finds that language.
  EXPECT_EQ(open("i", {"lang", "de"}), 2U);
  EXPECT_EQ(open("i", {"lang", "EN"}), 2U);
  EXPECT_EQ(open("i", {"lang", "de", "dir", "rtl"}), 4U);
  // For an attribute that names no language, the stack examines no language.
  EXPECT_EQ(open("b", {"dir", "ltr"}), 1U);
  for (int i = 0; i < 5; ++i) {
    stack.Close();
  }

  // The stack examines a hidden element's attributes, to find out that it is
  // hidden. It does not examine the attributes of an element inside it, which
  // names no language.
  EXPECT_EQ(open("p", {"hidden", "", "lang", "fr"}), 2U);
  EXPECT_EQ(said.display, StyleDisplay::kNone);
  EXPECT_EQ(open("b", {"lang", "it", "dir", "rtl", "align", "left"}), 0U);
  EXPECT_EQ(stack.Languages(), 2U);
  stack.Close();
  stack.Close();

  // The most work: every language that there is room for, and none of them the
  // one that an element names.
  for (std::size_t i = stack.Languages(); i < StyleStack::kMaxLanguages; ++i) {
    const std::string tag = "l" + std::to_string(i);
    open("p", {"lang", tag.c_str()});
    stack.Close();
  }
  EXPECT_EQ(stack.Languages(), StyleStack::kMaxLanguages);
  EXPECT_EQ(open("p", {"a", "", "b", "", "c", "", "lang", "one-more"}), StyleStack::MostWorkFor(4));
  EXPECT_EQ(StyleStack::MostWorkFor(4), 4 + StyleStack::kMaxLanguages);
  EXPECT_EQ(StyleStack::MostWorkFor(0), StyleStack::kMaxLanguages);
}

TEST(StyleStack, ReadsAnAttributeByItsWholeNameAsItIsWritten) {
  // Not by the start of a name, and not in a different case.
  EXPECT_EQ(Styles("", "",
                   "<d><p langs='de' xml:language='de' dirs='rtl' aligned='right' hiddens='' LANG='de' Dir='rtl'/>"
                   "<ol types='a' TYPE='a'><li/></ol></d>"),
            "d\n"
            " p: display block; margin 1em 0 1em 0\n"
            " ol: display block; margin 1em 0 1em 0; padding 0 0 0 40px\n"
            "  li: display list-item; marker decimal\n");
}

TEST(StyleStack, UsesTheFirstOfTwoAttributesWithTheSameName) {
  // A document cannot have them, but a caller that passes attributes might.
  std::vector<std::uint8_t> memory(StyleStack::kLanguagesBytes + (2 * StyleStack::kLevelBytes));
  StyleStack stack(memory);
  stack.Begin();
  const bn::epub::CssStyle nothing;
  const std::array<const char*, 9> pairs = {"dir", "rtl", "dir", "ltr", "align", "right", "align", "left", nullptr};
  ElementStyle said;
  stack.Open("p", bn::epub::XmlAttributes(pairs.data()), nothing, nothing, said);
  EXPECT_TRUE(said.rightToLeft);
  EXPECT_EQ(said.align, bn::epub::StyleAlign::kRight);
}

TEST(StyleStack, IgnoresClosingAnElementThatIsNotOpen) {
  std::vector<std::uint8_t> memory(StyleStack::kLanguagesBytes + (2 * StyleStack::kLevelBytes));
  StyleStack stack(memory);
  stack.Begin();
  stack.Close();
  EXPECT_EQ(stack.Depth(), 0U);
  const bn::epub::CssStyle nothing;
  ElementStyle said;
  stack.Open("b", bn::epub::XmlAttributes(nullptr), nothing, nothing, said);
  stack.Close();
  stack.Close();
  EXPECT_EQ(stack.Depth(), 0U);
  stack.Open("i", bn::epub::XmlAttributes(nullptr), nothing, nothing, said);
  EXPECT_EQ(said.text.bits, bn::epub::kTextItalic);
}

TEST(StyleStack, ReportsWhatAnyOpenElementPassesToItsDescendants) {
  std::vector<std::uint8_t> memory(StyleStack::kLanguagesBytes + (3 * StyleStack::kLevelBytes));
  StyleStack stack(memory);
  stack.Begin();
  const bn::epub::CssStyle nothing;
  const bn::epub::CssStyle twice = StyleSetting(bn::epub::CssProperty::kFontSize, 2000, bn::epub::CssUnit::kEm);
  // The pre is centered, and its letters are in uppercase and spaced.
  bn::epub::CssStyle centred = StyleSetting(bn::epub::CssProperty::kTextAlign, bn::epub::CssKeyword::kCenter);
  const auto transform = std::size_t{std::to_underlying(bn::epub::CssProperty::kTextTransform)};
  centred.values.at(transform) =
      StyleSetting(bn::epub::CssProperty::kTextTransform, bn::epub::CssKeyword::kUppercase).values.at(transform);
  centred.set |= std::uint64_t{1} << transform;
  const auto spacing = std::size_t{std::to_underlying(bn::epub::CssProperty::kLetterSpacing)};
  centred.values.at(spacing) =
      StyleSetting(bn::epub::CssProperty::kLetterSpacing, -50, bn::epub::CssUnit::kEm).values.at(spacing);
  centred.set |= std::uint64_t{1} << spacing;
  // It is also transparent, and the b is hidden too.
  const auto opacity = std::size_t{std::to_underlying(bn::epub::CssProperty::kOpacity)};
  centred.values.at(opacity) =
      StyleSetting(bn::epub::CssProperty::kOpacity, 0, bn::epub::CssUnit::kNumber).values.at(opacity);
  centred.set |= std::uint64_t{1} << opacity;
  bn::epub::CssStyle indent = StyleSetting(bn::epub::CssProperty::kTextIndent, 1500, bn::epub::CssUnit::kEm);
  const auto visibility = std::size_t{std::to_underlying(bn::epub::CssProperty::kVisibility)};
  indent.values.at(visibility) =
      StyleSetting(bn::epub::CssProperty::kVisibility, bn::epub::CssKeyword::kHidden).values.at(visibility);
  indent.set |= std::uint64_t{1} << visibility;
  const bn::epub::CssStyle lines = StyleSetting(bn::epub::CssProperty::kLineHeight, 20000, bn::epub::CssUnit::kPx);
  const std::array<const char*, 5> pairs = {"lang", "en", "dir", "rtl", nullptr};
  std::array<ElementStyle, 5> said;
  stack.Open("ol", bn::epub::XmlAttributes(pairs.data()), twice, nothing, said.at(0));
  stack.Open("pre", bn::epub::XmlAttributes(nullptr), centred, nothing, said.at(1));
  stack.Open("b", bn::epub::XmlAttributes(nullptr), indent, nothing, said.at(2));
  // Two elements deeper than the stack keeps.
  stack.Open("ul", bn::epub::XmlAttributes(nullptr), lines, nothing, said.at(3));
  stack.Open("i", bn::epub::XmlAttributes(nullptr), nothing, nothing, said.at(4));

  for (std::size_t index = 0; index < 5; ++index) {
    // What Open() reported for a kept element; and for one that is not kept,
    // what it reported for the deepest kept element.
    const ElementStyle& was = said.at(std::min<std::size_t>(index, 2));
    ElementStyle passes;
    passes.display = StyleDisplay::kNone;
    passes.margin.at(0).px = 7;
    stack.Passes(index, passes);
    EXPECT_EQ(passes.text, was.text) << index;
    EXPECT_EQ(passes.align, was.align) << index;
    EXPECT_EQ(passes.alignFromBook, was.alignFromBook) << index;
    EXPECT_EQ(passes.hasIndent, was.hasIndent) << index;
    EXPECT_EQ(passes.indent, was.indent) << index;
    EXPECT_EQ(passes.indentFromBook, was.indentFromBook) << index;
    EXPECT_EQ(passes.lineHeight, was.lineHeight) << index;
    EXPECT_EQ(passes.lineHeightFromBook, was.lineHeightFromBook) << index;
    EXPECT_EQ(passes.marker, was.marker) << index;
    EXPECT_EQ(passes.markerFromBook, was.markerFromBook) << index;
    EXPECT_EQ(passes.rightToLeft, was.rightToLeft) << index;
    EXPECT_EQ(passes.whiteSpace, was.whiteSpace) << index;
    EXPECT_EQ(passes.noQuotes, was.noQuotes) << index;
    EXPECT_EQ(passes.invisible, was.invisible) << index;
    EXPECT_EQ(passes.transparent, was.transparent) << index;
    EXPECT_EQ(stack.ShowsText(index), was.ShowsText()) << index;
    EXPECT_EQ(stack.ShowsPictures(index), was.ShowsPictures()) << index;
    // Passes() leaves the rest unchanged.
    EXPECT_EQ(passes.display, StyleDisplay::kNone);
    EXPECT_EQ(passes.margin.at(0).px, 7);
  }
  // The check is not empty: each of the three kept elements differs from the
  // one before.
  EXPECT_EQ(said.at(0).text.size, 2000);
  EXPECT_EQ(said.at(0).marker, bn::epub::StyleMarker::kDecimal);
  EXPECT_TRUE(said.at(0).rightToLeft);
  EXPECT_EQ(said.at(1).align, bn::epub::StyleAlign::kCenter);
  EXPECT_EQ(said.at(1).whiteSpace, bn::epub::StyleWhiteSpace::kAsWritten);
  EXPECT_EQ(said.at(1).text.transform, bn::epub::StyleTransform::kUppercase);
  EXPECT_EQ(said.at(1).text.letterSpacing, -100);
  EXPECT_FALSE(said.at(0).transparent);
  EXPECT_TRUE(said.at(1).transparent);
  EXPECT_FALSE(said.at(1).invisible);
  EXPECT_EQ(said.at(2).text.bits, bn::epub::kTextBold);
  EXPECT_TRUE(said.at(2).hasIndent);
  EXPECT_TRUE(said.at(2).invisible);
  EXPECT_EQ(stack.Lists(0), 1);
  EXPECT_EQ(stack.Lists(2), 1);
  EXPECT_EQ(stack.Lists(3), 1) << "the stack does not count the list that is too deep to keep";

  // An element that is not open passes the style of an element inside no
  // element.
  ElementStyle passes = said.at(2);
  stack.Passes(5, passes);
  EXPECT_EQ(passes.text, TextStyle{});
  EXPECT_EQ(passes.align, bn::epub::StyleAlign::kUnset);
  EXPECT_FALSE(passes.hasIndent);
  EXPECT_FALSE(passes.rightToLeft);
  EXPECT_FALSE(passes.invisible);
  EXPECT_FALSE(passes.transparent);
  EXPECT_TRUE(stack.ShowsText(5));
  EXPECT_TRUE(stack.ShowsPictures(5));
  EXPECT_EQ(passes.whiteSpace, bn::epub::StyleWhiteSpace::kCollapsed);
  EXPECT_EQ(passes.marker, bn::epub::StyleMarker::kDisc);
  EXPECT_EQ(stack.Lists(5), 0);
  for (int i = 0; i < 5; ++i) {
    stack.Close();
  }
  passes = said.at(2);
  stack.Passes(0, passes);
  EXPECT_EQ(passes.text, TextStyle{});
  EXPECT_EQ(stack.Lists(0), 0);

  // With no memory, every element passes the style of an element inside no
  // element.
  StyleStack none(std::span<std::uint8_t>{});
  none.Begin();
  none.Open("b", bn::epub::XmlAttributes(nullptr), nothing, nothing, said.at(0));
  passes = said.at(2);
  none.Passes(0, passes);
  EXPECT_EQ(passes.text, TextStyle{});
  EXPECT_EQ(none.Lists(0), 0);
}

TEST(StyleStack, NamesTheValuesItReportsAndWhatItLeavesOut) {
  EXPECT_STREQ(bn::epub::StyleDisplayName(StyleDisplay::kNone), "none");
  EXPECT_STREQ(bn::epub::StyleDisplayName(StyleDisplay::kInline), "inline");
  EXPECT_STREQ(bn::epub::StyleDisplayName(StyleDisplay::kBlock), "block");
  EXPECT_STREQ(bn::epub::StyleDisplayName(StyleDisplay::kListItem), "list-item");
  EXPECT_STREQ(bn::epub::StyleAlignName(bn::epub::StyleAlign::kUnset), "unset");
  EXPECT_STREQ(bn::epub::StyleAlignName(bn::epub::StyleAlign::kEnd), "end");
  EXPECT_STREQ(bn::epub::StyleMarkerName(bn::epub::StyleMarker::kNone), "none");
  EXPECT_STREQ(bn::epub::StyleMarkerName(bn::epub::StyleMarker::kDecimalLeadingZero), "decimal-leading-zero");
  EXPECT_STREQ(bn::epub::StyleMarkerName(bn::epub::StyleMarker::kUpperRoman), "upper-roman");
  EXPECT_STREQ(bn::epub::StyleQuoteName(StyleQuote::kNone), "none");
  EXPECT_STREQ(bn::epub::StyleQuoteName(StyleQuote::kOpen), "open-quote");
  EXPECT_STREQ(bn::epub::StyleQuoteName(StyleQuote::kClose), "close-quote");
  EXPECT_STREQ(bn::epub::StyleQuoteName(StyleQuote::kNoOpen), "no-open-quote");
  EXPECT_STREQ(bn::epub::StyleQuoteName(StyleQuote::kNoClose), "no-close-quote");
  std::vector<std::string> names;
  for (std::size_t kind = 0; kind < bn::epub::kStyleLeftOutKinds; ++kind) {
    names.emplace_back(bn::epub::StyleLeftOutName(static_cast<StyleLeftOut>(kind)));
    EXPECT_NE(names.back(), "?");
  }
  std::ranges::sort(names);
  EXPECT_EQ(std::ranges::adjacent_find(names), names.end()) << "each kind has a name of its own";
}

}  // namespace
