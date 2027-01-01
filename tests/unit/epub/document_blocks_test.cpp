#include "epub/document_blocks.h"

#include <gtest/gtest.h>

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
#include "epub/style_stack.h"
#include "epub/xml.h"
#include "style_text.h"

namespace {

using bn::epub::BlockChange;
using bn::epub::BlockKind;
using bn::epub::BlockRecord;
using bn::epub::DocumentBlocks;
using bn::epub::ElementStyle;
using bn::epub::StyleLength;
using bn::epub::StyleStack;
using bn::epub::TextStyle;
using bn::test::LengthText;
using bn::test::StyleSetting;

std::span<const std::uint8_t> Bytes(std::string_view text) {
  // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): characters, as the bytes they are.
  return {reinterpret_cast<const std::uint8_t*>(text.data()), text.size()};
}

// Appends `*` to what the book declared.
std::string Mark(const std::string& what, bool fromBook) { return fromBook ? what + "*" : what; }

// Describes a text style: "plain", or each property that differs from plain
// text, separated by spaces, with a `*` after what the book declared.
std::string Style(const TextStyle& text, const StyleStack& stack) {
  constexpr std::array<const char*, 7> kNames = {"bold",       "italic", "underline", "line-through",
                                                 "small-caps", "raised", "lowered"};
  std::string out;
  const auto add = [&out](const std::string& part) {
    out += out.empty() ? "" : " ";
    out += part;
  };
  if (text.size != 1000 || text.sizeFromBook) {
    add(Mark(std::to_string(text.size), text.sizeFromBook));
  }
  for (std::size_t i = 0; i < kNames.size(); ++i) {
    if (((std::uint32_t{text.bits} >> i) & 1U) != 0) {
      add(Mark(kNames.at(i), ((std::uint32_t{text.fromBook} >> i) & 1U) != 0));
    }
  }
  if (text.family != bn::epub::CssFamilyClass::kUnset) {
    add(Mark(bn::epub::CssFamilyClassName(text.family), text.familyFromBook));
  }
  if (text.language != 0) {
    add("in-" + std::string(stack.Language(text.language)));
  }
  return out.empty() ? "plain" : out;
}

// The parts of a block's record that differ from the default, each with a name.
using Parts = std::vector<std::pair<std::string, std::string>>;

Parts Record(const BlockRecord& record, const StyleStack& stack) {
  Parts parts;
  if (record.align != bn::epub::StyleAlign::kUnset || record.alignFromBook) {
    parts.emplace_back("align", Mark(bn::epub::StyleAlignName(record.align), record.alignFromBook));
  }
  if (record.rightToLeft) {
    parts.emplace_back("direction", "right-to-left");
  }
  if (record.spacesAsWritten) {
    parts.emplace_back("spaces", "as-written");
  }
  if (record.size != 1000 || record.sizeFromBook) {
    parts.emplace_back("size", Mark(std::to_string(record.size), record.sizeFromBook));
  }
  if (record.lineHeight.kind == bn::epub::StyleLineHeight::Kind::kMultiple) {
    parts.emplace_back("lines", Mark("x" + std::to_string(record.lineHeight.multiple), record.lineHeightFromBook));
  } else if (record.lineHeight.kind == bn::epub::StyleLineHeight::Kind::kLength) {
    parts.emplace_back("lines", Mark(LengthText(record.lineHeight.length), record.lineHeightFromBook));
  } else if (record.lineHeightFromBook) {
    parts.emplace_back("lines", "normal*");
  }
  if (record.hasIndent) {
    parts.emplace_back("indent", Mark(LengthText(record.indent), record.indentFromBook));
  }
  if (!record.marginLeft.IsZero() || record.marginLeftFromBook) {
    parts.emplace_back("left", Mark(LengthText(record.marginLeft), record.marginLeftFromBook));
  }
  if (!record.marginRight.IsZero() || record.marginRightFromBook) {
    parts.emplace_back("right", Mark(LengthText(record.marginRight), record.marginRightFromBook));
  }
  if (!record.spaceBefore.IsZero() || record.spaceBeforeFromBook) {
    parts.emplace_back("above", Mark(LengthText(record.spaceBefore), record.spaceBeforeFromBook));
  }
  std::string breaks;
  if (record.breakBefore) {
    breaks += "page-before ";
  }
  if (record.keepWithPrevious || record.keepWithPreviousFromBook) {
    breaks += Mark("with-previous", record.keepWithPreviousFromBook) + " ";
  }
  if (record.keepWithNext || record.keepWithNextFromBook) {
    breaks += Mark(record.keepWithNext ? "with-next" : "not-with-next", record.keepWithNextFromBook) + " ";
  }
  if (record.keepTogether) {
    breaks += "together ";
  }
  if (!breaks.empty()) {
    breaks.pop_back();
    parts.emplace_back("breaks", breaks);
  }
  if (record.floated) {
    parts.emplace_back("floated", "yes");
  }
  if (record.note) {
    parts.emplace_back("note", "yes");
  }
  if (record.centred) {
    parts.emplace_back("centred", LengthText(record.width));
  }
  if (record.ruleLine || record.ruleLineFromBook) {
    parts.emplace_back("line", std::string(record.ruleLine ? "yes" : "no") + (record.ruleLineFromBook ? "*" : ""));
  }
  if (record.quoteDepth != 0) {
    parts.emplace_back("quotes", std::to_string(record.quoteDepth));
  }
  if (record.listDepth != 0) {
    parts.emplace_back("lists", std::to_string(record.listDepth));
  }
  if (record.hasMarker) {
    // The item's own marker, and then each outer marker with its offset.
    std::string marker =
        Mark(bn::epub::StyleMarkerName(record.marker), record.markerFromBook) + " " + std::to_string(record.number);
    for (std::size_t i = 0; i < record.outerMarkers; ++i) {
      const bn::epub::BlockOuterMarker& outer = record.outer.at(i);
      marker += std::string(", ") + bn::epub::StyleMarkerName(outer.marker) + " " + std::to_string(outer.number) +
                " out " + LengthText(outer.offset);
    }
    parts.emplace_back("marker", marker);
  }
  if (record.hasFirstLetter) {
    parts.emplace_back("letter",
                       std::string(record.firstLetterFloated ? "floated " : "") + Style(record.firstLetter, stack));
  }
  if (record.beginsFloated) {
    parts.emplace_back("begins", "floated");
  }
  if (record.inCell) {
    // Table, row, column, spans, a header cell, depth.
    parts.emplace_back("cell", std::to_string(record.table) + " " + std::to_string(record.row) + " " +
                                   std::to_string(record.column) + " " + std::to_string(record.rowSpan) + "x" +
                                   std::to_string(record.columnSpan) + (record.headerCell ? " th" : "") + " d" +
                                   std::to_string(record.tableDepth));
  }
  return parts;
}

// The result of walking through a document.
struct Walked {
  // A line for each block. It begins with the block's kind, the level of a
  // heading, and ":". The requested parts of the block's record follow, each as a
  // name and a value, separated by "; ", and then " |". The contents of the block
  // follow, in order:
  //   [style]  text in another style begins, if the test requested styles
  //   /        a line ends
  //   ~        a line may end
  //   #        a picture
  //   <        the floated text that began the block ends
  //   .        the block ends
  std::string lines;
  std::uint32_t mostWork = 0;
  bool withinWork = true;
  std::size_t blocks = 0;
  std::uint32_t tablesLeftOut = 0;
  std::uint32_t listsLeftOut = 0;
  std::uint32_t drawingsLeftOut = 0;
  std::uint32_t markersLeftOut = 0;
  int walks = 0;  // The number of walks: 2 if DocumentBlocks needed a second.
};

// Walks through `document` with a cascade over the rules of `sheet` and a
// DocumentBlocks that keeps `levels` open elements. Walks through it a second time
// if NeedsAgain() returns true. Returns the result of the last walk.
// `only` names the parts of the records to report, separated by spaces, and
// "style" for the styles of text. If it is empty, the result has every part.
// If `first` is not empty, the first walk reads it instead of `document`.
Walked Walk(std::string_view only, std::string_view sheet, std::string_view document, std::size_t levels = 32,
            std::string_view first = {}) {
  class Walker final : public bn::epub::XmlHandler {
   public:
    Walker(bn::epub::CssCascade& cascade, DocumentBlocks& blocks, Walked& walked, std::string_view only)
        : cascade_(cascade), blocks_(blocks), walked_(walked), only_(" " + std::string(only) + " ") {}

    void OnStartElement(std::string_view name, const bn::epub::XmlAttributes& attributes) noexcept override {
      bn::epub::CssStyle style;
      bn::epub::CssStyle firstLetter;
      cascade_.Open(name, attributes, style, firstLetter);
      const std::size_t depth = blocks_.Depth();
      ElementStyle said;
      Tell(blocks_.Open(name, attributes, style, firstLetter, said), 0, attributes.Count(), 0);
      EXPECT_EQ(blocks_.Depth(), depth + 1);
      if (bn::epub::IsPicture(name)) {
        Tell(blocks_.Picture(), '#', 0, 0);
      }
    }
    void OnEndElement(std::string_view /*name*/) noexcept override {
      cascade_.Close();
      Tell(blocks_.Close(), 0, 0, 0);
    }
    void OnText(std::string_view text) noexcept override { Tell(blocks_.Text(text), 't', 0, text.size()); }
    void OnEntity(std::string_view /*name*/) noexcept override { Tell(blocks_.Text("&"), 't', 0, 1); }

   private:
    bool Asked(const std::string& part) const {
      return only_ == "  " || only_.find(" " + part + " ") != std::string::npos;
    }

    // Returns the kind of the block that began, and the requested parts of its
    // record.
    std::string Begun() const {
      const BlockRecord& record = blocks_.Record();
      std::string out = bn::epub::BlockKindName(record.kind);
      if (record.headingLevel != 0) {
        out += " " + std::to_string(record.headingLevel);
      }
      std::string told;
      for (const auto& [part, what] : Record(record, blocks_.Styles())) {
        if (Asked(part)) {
          told += told.empty() ? "" : "; ";
          told += part;
          told += ' ';
          told += what;
        }
      }
      return out + ":" + (told.empty() ? "" : " " + told) + " |";
    }

    void Tell(const BlockChange& change, char content, std::size_t attributes, std::size_t textBytes) {
      walked_.mostWork = std::max(walked_.mostWork, blocks_.Work());
      walked_.withinWork =
          walked_.withinWork && blocks_.Work() <= DocumentBlocks::MostWorkFor(attributes, textBytes, blocks_.Levels());
      std::string& out = walked_.lines;
      if (change.ends) {
        EXPECT_TRUE(open_);
        out += ".\n";
        open_ = false;
      }
      if (change.empty) {
        // The call began and ended a block of one empty line.
        EXPECT_FALSE(open_);
        EXPECT_FALSE(blocks_.HasBlock());
        ++walked_.blocks;
        out += Begun() + " /.\n";
      }
      if (change.begins) {
        EXPECT_FALSE(open_);
        EXPECT_TRUE(blocks_.HasBlock());
        open_ = true;
        styled_ = false;
        ++walked_.blocks;
        out += Begun();
      }
      EXPECT_EQ(blocks_.HasBlock(), open_);
      if (change.lineEnds) {
        EXPECT_TRUE(open_);
        out += " /";
      }
      if (change.mayEnd) {
        EXPECT_TRUE(open_);
        out += " ~";
      }
      if (change.floatEnds) {
        EXPECT_TRUE(open_);
        out += " <";
      }
      if (content == '#' && change.shown) {
        out += " #";
      }
      if (content == 't' && change.shown) {
        EXPECT_TRUE(open_);
        const TextStyle style = blocks_.TextNow();
        if (Asked("style") && (!styled_ || !(style == style_))) {
          out += " [" + Style(style, blocks_.Styles()) + "]";
        }
        style_ = style;
        styled_ = true;
      }
      if (content != 0 && !change.shown) {
        EXPECT_FALSE(change.begins);
      }
    }

    bn::epub::CssCascade& cascade_;
    DocumentBlocks& blocks_;
    Walked& walked_;
    std::string only_;
    bool open_ = false;
    bool styled_ = false;
    TextStyle style_;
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
  std::vector<std::uint8_t> memory(levels == 0 ? 0
                                               : StyleStack::kLanguagesBytes + (levels * DocumentBlocks::kLevelBytes));
  DocumentBlocks blocks(memory);
  EXPECT_EQ(blocks.Levels(), levels);
  blocks.Begin();

  Walked walked;
  std::vector<std::uint8_t> parserMemory(65536);
  bn::epub::XmlParser parser(parserMemory);
  for (bool again = false;; again = true) {
    if (again) {
      blocks.BeginAgain();
      EXPECT_FALSE(blocks.NeedsAgain());
    }
    walked = Walked{};
    walked.walks = again ? 2 : 1;
    cascade.Begin(sheets);
    const std::string_view walking = !again && !first.empty() ? first : document;
    bn::core::MemoryByteSource source(Bytes(walking));
    Walker walker(cascade, blocks, walked, only);
    EXPECT_EQ(parser.Parse(source, walker), bn::epub::XmlStatus::kOk) << walking;
    EXPECT_EQ(blocks.Depth(), 0U);
    EXPECT_TRUE(walked.withinWork);
    walked.tablesLeftOut = blocks.TablesLeftOut();
    walked.listsLeftOut = blocks.ListsLeftOut();
    walked.drawingsLeftOut = blocks.DrawingsLeftOut();
    walked.markersLeftOut = blocks.MarkersLeftOut();
    if (again || !blocks.NeedsAgain()) {
      return walked;
    }
  }
}

std::string Blocks(std::string_view only, std::string_view sheet, std::string_view document) {
  return Walk(only, sheet, document).lines;
}

TEST(DocumentBlocks, MakesABlockFromItsContentNotFromAnElement) {
  EXPECT_EQ(Blocks("none", "",
                   "<html><body><div>one</div><div><p>two</p><p>three</p></div><div>four<p>five</p>six</div>"
                   "<div></div><p> </p><div><p/><p>seven</p></div></body></html>"),
            "paragraph: |.\n"
            "paragraph: |.\n"
            "paragraph: |.\n"
            "paragraph: |.\n"
            "paragraph: |.\n"
            "paragraph: |.\n"
            "paragraph: |.\n");
}

TEST(DocumentBlocks, BeginsAndEndsNoBlockAtAnInlineElement) {
  EXPECT_EQ(Blocks("style", "", "<body><p>one <i>two <b>three</b></i> four<span/> five</p> <i>six</i> seven</body>"),
            "paragraph: | [plain] [italic] [bold italic] [plain].\n"
            // The white space before the `i` begins no block.
            "paragraph: | [italic] [plain].\n");
}

TEST(DocumentBlocks, EndsAndBeginsBlocksAtAnElementTheBookMakesABlock) {
  // A line of verse written as a `span` that is a block, in a paragraph.
  EXPECT_EQ(Blocks("none", "span { display: block } div { display: inline }",
                   "<body><p><span>one</span><span>two</span> three</p><div>four</div> five</body>"),
            "paragraph: |.\n"
            "paragraph: |.\n"
            "paragraph: |.\n"
            // The `div` is inline, so its text and the text after it are one block.
            "paragraph: |.\n");
}

TEST(DocumentBlocks, LeavesOpenABlockThatIsOpenWhenTheDocumentEnds) {
  // No block element closes after it.
  EXPECT_EQ(Blocks("none", "", "<span>one</span>"), "paragraph: |");
  EXPECT_EQ(Walk("none", "", "<span> </span>").blocks, 0U);
}

TEST(DocumentBlocks, SetsABlocksKindFromTheNearestEnclosingElementThatNamesOne) {
  EXPECT_EQ(Blocks("none", "",
                   "<body><h1>a</h1><h2>b</h2><h3>c</h3><h4>d</h4><h5>e</h5><H6>f</H6><h7>g</h7><h0>g</h0>"
                   "<h2><div>h</div><span>i</span></h2><div><h3>j</h3>k</div><p>l</p></body>"),
            "heading 1: |.\n"
            "heading 2: |.\n"
            "heading 3: |.\n"
            "heading 4: |.\n"
            "heading 5: |.\n"
            "heading 6: |.\n"
            // `h7` and `h0` are unknown elements, and therefore inline.
            "paragraph: |.\n"
            // Every block inside a heading is a heading.
            "heading 2: |.\n"
            "heading 2: |.\n"
            "heading 3: |.\n"
            "paragraph: |.\n"
            "paragraph: |.\n");
}

TEST(DocumentBlocks, MakesTheFirstBlockInsideAnItemAListItemWithTheItemsMarker) {
  EXPECT_EQ(Blocks("marker", "",
                   "<body><ul><li>one</li><li><p>two</p><p>three</p></li><li><div><div>four</div></div>five</li>"
                   "<li><ul><li>six</li></ul>seven</li><li><h3>eight</h3><p>nine</p></li><li><hr/>ten</li>"
                   "<li></li><li> </li><li>eleven</li></ul></body>"),
            "list-item: marker disc 1 |.\n"
            "list-item: marker disc 2 |.\n"
            // The later blocks of an item are paragraphs.
            "paragraph: |.\n"
            // The first block can be at any depth in the item.
            "list-item: marker disc 3 |.\n"
            "paragraph: |.\n"
            // This is the first block of two items. The offset of the outer
            // marker is the inner list's padding.
            "list-item: marker circle 1, disc 4 out 40px |.\n"
            "paragraph: |.\n"
            // The heading is nearer than the item, and still has the item's marker.
            "heading 3: marker disc 5 |.\n"
            "paragraph: |.\n"
            // A rule has no marker, so the text after it has the item's.
            "rule: |.\n"
            "list-item: marker disc 6 |.\n"
            "list-item: marker disc 7 | /.\n"
            "list-item: marker disc 8 | /.\n"
            "list-item: marker disc 9 |.\n");
}

TEST(DocumentBlocks, GivesTheFirstBlockOfNestedItemsTheMarkersOfTheItemsAroundItsOwn) {
  EXPECT_EQ(Blocks("marker", "ol { padding-left: 2em } li { margin-left: 8px } .none { list-style-type: none }",
                   "<body><ol><li><ul><li><ol start='4'><li>deep</li></ol></li></ul>after</li>"
                   "<li class='none'><ul><li>none outside</li></ul></li>"
                   "<li><ul class='none'><li>none inside</li></ul></li></ol></body>"),
            // Each offset is the sum of the margins and paddings between the
            // item and the block.
            "list-item: marker decimal 4, circle 1 out 2em+8px, decimal 1 out 2em+56px |.\n"
            "paragraph: |.\n"
            // The record leaves out an outer marker that is none.
            "list-item: marker circle 1 |.\n"
            // If the item's own marker is none, the record still has the outer marker.
            "list-item: marker none* 1, decimal 3 out 48px |.\n");
}

TEST(DocumentBlocks, MeasuresAnOuterItemsSideOnTheRightInABlockReadFromRightToLeft) {
  EXPECT_EQ(Blocks("marker", "ul { padding-left: 0; padding-right: 40px }",
                   "<body dir='rtl'><ul><li><ul><li>x</li></ul></li></ul></body>"),
            "list-item: marker circle 1, disc 1 out 40px |.\n");
}

TEST(DocumentBlocks, KeepsTheNearestOuterMarkersAndCountsTheOthers) {
  const Walked walked = Walk("marker", "ul { padding-left: 8px }",
                             "<body><ul><li><ul><li><ul><li><ul><li><ul><li>deep</li></ul></li></ul></li></ul></li>"
                             "</ul></li></ul><ul><li><ul><li>two</li></ul></li></ul></body>");
  EXPECT_EQ(walked.lines,
            "list-item: marker square 1, square 1 out 8px, square 1 out 16px, circle 1 out 24px |.\n"
            "list-item: marker circle 1, disc 1 out 8px |.\n");
  EXPECT_EQ(walked.markersLeftOut, 1U);
}

TEST(DocumentBlocks, MakesAnItemWithNothingInItABlockOfOneEmptyLine) {
  EXPECT_EQ(Blocks("marker", ".none { list-style-type: none } .gone { display: none } .item { display: list-item }",
                   "<body><ul><li>one</li><li/><li><span></span> </li><li class='none'/><li class='gone'/>"
                   "<li><hr/></li><hr class='item'/><li><ul><li/></ul></li><li>after</li></ul><svg><li/></svg>"
                   "</body>"),
            "list-item: marker disc 1 |.\n"
            "list-item: marker disc 2 | /.\n"
            // An item with only white space and empty inline elements is empty.
            "list-item: marker disc 3 | /.\n"
            // The items with no marker, with `display: none`, and in the
            // drawing make no block. An item with only a rule is empty,
            "rule: |.\n"
            "list-item: marker disc 5 | /.\n"
            // but an item that is itself a rule is not.
            "rule: |.\n"
            // An empty item nested directly in an item has the outer item's marker too.
            "list-item: marker circle 1, disc 7 out 40px | /.\n"
            "list-item: marker disc 8 |.\n");
}

TEST(DocumentBlocks, MakesTheFirstBlockInsideACellATableCell) {
  EXPECT_EQ(Blocks("marker", "td.inline { display: inline }",
                   "<body><table><tr><th>one</th><td>two<p>three</p>four</td></tr>"
                   "<tr><td><ul><li>five</li></ul></td><td><h2>six</h2></td><td/>"
                   "<td class='inline'>seven</td></tr></table></body>"),
            "table-cell: |.\n"
            "table-cell: |.\n"
            "paragraph: |.\n"
            "paragraph: |.\n"
            // The item is nearer than the cell.
            "list-item: marker disc 1 |.\n"
            "heading 2: |.\n"
            // An inline `td` is not a cell.
            "paragraph: |.\n");
}

TEST(DocumentBlocks, KeepsTheMarkerInItsCellWhenTheOnlyTextIsOffPage) {
  EXPECT_EQ(Blocks("cell", "td { display: list-item } span { position: absolute; left: -999em }",
                   "<table><tr><td><span>title</span></td></tr></table>"),
            "list-item: cell 0 0 0 1x1 d1 | /.\n");
}

TEST(DocumentBlocks, RecordsForABlockInACellWhereTheCellIsInItsTable) {
  EXPECT_EQ(Blocks("cell", "",
                   "<body><table><tr><th colspan='2'>a</th><th rowspan='3'>b</th><td>c</td></tr>"
                   "<tr><td rowspan='2'>d</td><td>e</td><td>f</td></tr>"
                   "<tr><td>g<p>h</p></td><td>i</td></tr></table></body>"),
            "table-cell: cell 0 0 0 1x2 th d1 |.\n"
            "table-cell: cell 0 0 2 3x1 th d1 |.\n"
            "table-cell: cell 0 0 3 1x1 d1 |.\n"
            "table-cell: cell 0 1 0 2x1 d1 |.\n"
            "table-cell: cell 0 1 1 1x1 d1 |.\n"
            "table-cell: cell 0 1 3 1x1 d1 |.\n"
            "table-cell: cell 0 2 1 1x1 d1 |.\n"
            // The later blocks of a cell record the cell too.
            "paragraph: cell 0 2 1 1x1 d1 |.\n"
            "table-cell: cell 0 2 3 1x1 d1 |.\n");
}

TEST(DocumentBlocks, NumbersTablesAndEndsRowspansWhereARowGroupOpensOrCloses) {
  EXPECT_EQ(Blocks("cell", "",
                   "<body><p>before</p><table><tr><td>a</td></tr></table><p>between</p>"
                   "<table><td>outside a row</td><tr><td rowspan='5'>b</td><td>c</td></tr>"
                   "<tbody><tr><td rowspan='5'>d</td></tr></tbody><tr><td>e</td></tr></table></body>"),
            "paragraph: |.\n"
            "table-cell: cell 0 0 0 1x1 d1 |.\n"
            "paragraph: |.\n"
            "table-cell: cell 1 0 0 1x1 d1 |.\n"
            "table-cell: cell 1 1 0 5x1 d1 |.\n"
            "table-cell: cell 1 1 1 1x1 d1 |.\n"
            // When a row group opens, it ends the rowspans of earlier rows,
            "table-cell: cell 1 2 0 5x1 d1 |.\n"
            // and when it closes, it ends its own.
            "table-cell: cell 1 3 0 1x1 d1 |.\n");
}

TEST(DocumentBlocks, ReadsASpanAsOneUnlessItIsAWholeNumberOfAtLeastOneAndClampsItTo255) {
  EXPECT_EQ(Blocks("cell", "",
                   "<body><table><tr><td rowspan='0'>a</td><td colspan='x'>b</td><td rowspan='-2'>c</td>"
                   "<td rowspan='+2' colspan='3000'>d</td><td colspan='1234567890'>e</td></tr></table></body>"),
            "table-cell: cell 0 0 0 1x1 d1 |.\n"
            "table-cell: cell 0 0 1 1x1 d1 |.\n"
            "table-cell: cell 0 0 2 1x1 d1 |.\n"
            "table-cell: cell 0 0 3 2x255 d1 |.\n"
            "table-cell: cell 0 0 258 1x1 d1 |.\n");
}

TEST(DocumentBlocks, RecordsTheInnerCellForABlockInANestedTablesCellAndOtherwiseTheOuter) {
  EXPECT_EQ(Blocks("cell", "",
                   "<body><table><tr><td>a<table><caption>cap</caption><tr><td>b</td><th>c</th></tr></table>d</td>"
                   "<td>e</td></tr></table></body>"),
            "table-cell: cell 0 0 0 1x1 d1 |.\n"
            // A caption of the inner table is in the outer cell.
            "paragraph: cell 0 0 0 1x1 d1 |.\n"
            "table-cell: cell 1 0 0 1x1 d2 |.\n"
            "table-cell: cell 1 0 1 1x1 th d2 |.\n"
            "paragraph: cell 0 0 0 1x1 d1 |.\n"
            "table-cell: cell 0 0 1 1x1 d1 |.\n");
}

TEST(DocumentBlocks, TreatsACellInsideACellOfItsTableAsPartOfThatCellAndAnInlineCellAsNoCell) {
  EXPECT_EQ(Blocks("cell", "td.inline { display: inline }",
                   "<body><table><tr><td>a<td>b</td>c</td><td>d</td><td class='inline'>e</td></tr></table>"
                   "<td>no table</td></body>"),
            "table-cell: cell 0 0 0 1x1 d1 |.\n"
            // Its name makes it a table cell, but it records the position of
            // the outer cell.
            "table-cell: cell 0 0 0 1x1 d1 |.\n"
            "paragraph: cell 0 0 0 1x1 d1 |.\n"
            "table-cell: cell 0 0 1 1x1 d1 |.\n"
            // An inline `td` opens no cell.
            "paragraph: |.\n"
            "table-cell: |.\n");
}

TEST(DocumentBlocks, TreatsATableDeeperThanItTracksAsNoTableAndCountsIt) {
  std::string document = "<body>";
  for (int depth = 1; depth <= 6; ++depth) {
    document += "<table><tr><td>" + std::to_string(depth);
  }
  for (int depth = 1; depth <= 6; ++depth) {
    document += "</td></tr></table>";
  }
  // DocumentBlocks ignores a rowspan beyond the columns that it tracks.
  document += "<table><tr><td colspan='64'>w</td><td rowspan='2'>x</td></tr><tr><td>y</td></tr></table></body>";
  const Walked walked = Walk("cell", "", document);
  EXPECT_EQ(walked.lines,
            "table-cell: cell 0 0 0 1x1 d1 |.\n"
            "table-cell: cell 1 0 0 1x1 d2 |.\n"
            "table-cell: cell 2 0 0 1x1 d3 |.\n"
            "table-cell: cell 3 0 0 1x1 d4 |.\n"
            "table-cell: cell 3 0 0 1x1 d4 |.\n"
            "table-cell: cell 3 0 0 1x1 d4 |.\n"
            "table-cell: cell 4 0 0 1x64 d1 |.\n"
            "table-cell: cell 4 0 64 2x1 d1 |.\n"
            "table-cell: cell 4 1 0 1x1 d1 |.\n");
  // DocumentBlocks counts the fifth nested table and the rowspan, but not the
  // sixth table, which is inside a table that it ignores.
  EXPECT_EQ(walked.tablesLeftOut, 2U);
  std::vector<std::uint8_t> memory(StyleStack::kLanguagesBytes + (32 * DocumentBlocks::kLevelBytes));
  DocumentBlocks blocks(memory);
  blocks.Begin();
  const bn::epub::CssStyle nothing;
  ElementStyle said;
  for (std::size_t depth = 0; depth < DocumentBlocks::kMostOpenTables + 2; ++depth) {
    blocks.Open("table", bn::epub::XmlAttributes(nullptr), nothing, nothing, said);
  }
  EXPECT_EQ(blocks.TablesLeftOut(), 1U);
}

TEST(DocumentBlocks, MakesARuleABlockByItself) {
  EXPECT_EQ(Blocks("above", "hr.none { display: none } hr.inline { display: inline }",
                   "<body><p>one</p><hr/><p>two</p>three<hr class='inline'/>four<hr class='none'/>five<HR/></body>"),
            "paragraph: above 1em |.\n"
            "rule: above 1em |.\n"
            "paragraph: above 1em |.\n"
            "paragraph: above 1em |.\n"
            // An inline `hr` is still a rule, but one of `display: none` is not.
            "rule: above 0.5em |.\n"
            "paragraph: above 0.5em |.\n"
            "rule: above 0.5em |.\n");
}

TEST(DocumentBlocks, RecordsALineForARuleWhoseBorderShowsAlongItsTopOrBottom) {
  EXPECT_EQ(Blocks("line",
                   "hr.none { border: none } hr.top { border-bottom: none } hr.zero { border-width: 0 } "
                   "hr.under { border: none; border-bottom: 1px solid } p { border-top: 1px solid }",
                   "<body><hr/><hr class='none'/><hr class='top'/><hr class='zero'/><hr class='under'/><HR/>"
                   "<p>one</p></body>"),
            // By HTML's default, an `hr` has a line.
            "rule: line yes |.\n"
            "rule: line no* |.\n"
            "rule: line yes* |.\n"
            "rule: line no* |.\n"
            "rule: line yes* |.\n"
            "rule: line yes |.\n"
            // Only a rule records a line.
            "paragraph: |.\n");
}

TEST(DocumentBlocks, NumbersEachItemNextInItsListUnlessItsValueSetsAnother) {
  EXPECT_EQ(
      Blocks("marker", ".item { display: list-item } .gone { display: none }",
             "<body><ol><li>a</li><li>b</li><li value='7'>c</li><li>d</li><li value='x'>e</li>"
             "<li class='gone'>f</li><li value='-3'>g</li><li>h</li><div><li>i</li></div>"
             "<ol><li>j</li></ol><li>k</li></ol>"
             "<ol start='5'><li>l</li><li>m</li></ol><ol start='-1'><li>n</li><li>o</li><li>p</li></ol>"
             "<ol start='1x'><li>q</li></ol><ol start='+12'><li>r</li></ol><ol start='0000000010'><li>s</li></ol>"
             "<ol start='999999999'><li>t</li><li>u</li></ol><ul start='3'><li>v</li></ul>"
             "<ol start=''><li>a</li><li value='-'>b</li><li value='1.5'>c</li><li value='+'>d</li></ol>"
             "<li>w</li><li value='4'>x</li><p class='item' value='2'>y</p><ol><p class='item'>z</p></ol></body>"),
      "list-item: marker decimal 1 |.\n"
      "list-item: marker decimal 2 |.\n"
      "list-item: marker decimal 7 |.\n"
      "list-item: marker decimal 8 |.\n"
      // DocumentBlocks ignores a value that is not a whole number.
      "list-item: marker decimal 9 |.\n"
      // An item of `display: none` has no number.
      "list-item: marker decimal -3 |.\n"
      "list-item: marker decimal -2 |.\n"
      // An item can be at any depth in its list.
      "list-item: marker decimal -1 |.\n"
      // A nested list has its own numbers, and then the outer list continues.
      "list-item: marker decimal 1 |.\n"
      "list-item: marker decimal 0 |.\n"
      "list-item: marker decimal 5 |.\n"
      "list-item: marker decimal 6 |.\n"
      "list-item: marker decimal -1 |.\n"
      "list-item: marker decimal 0 |.\n"
      "list-item: marker decimal 1 |.\n"
      // A start that is not a whole number of at most nine digits counts as 1.
      "list-item: marker decimal 1 |.\n"
      "list-item: marker decimal 12 |.\n"
      "list-item: marker decimal 1 |.\n"
      "list-item: marker decimal 999999999 |.\n"
      "list-item: marker decimal 1000000000 |.\n"
      "list-item: marker disc 3 |.\n"
      // An empty value, a sign alone, and a number with a fraction are not whole numbers.
      "list-item: marker decimal 1 |.\n"
      "list-item: marker decimal 2 |.\n"
      "list-item: marker decimal 3 |.\n"
      "list-item: marker decimal 4 |.\n"
      // An item outside any list has the number 1, or its own value.
      "list-item: marker disc 1 |.\n"
      "list-item: marker disc 4 |.\n"
      // An element of `display: list-item` is a list item.
      "list-item: marker disc 2 |.\n"
      "list-item: marker decimal 1 |.\n");
}

TEST(DocumentBlocks, NumbersTheItemsOfAReversedListDownFromItsStartOrFromHowManyItHas) {
  const Walked walked = Walk(
      "marker", ".gone { display: none }",
      "<body><ol reversed=''><li>a</li><li>b</li><li>c</li></ol>"
      "<ol reversed='reversed' start='10'><li>d</li><li>e</li></ol>"
      "<ol reversed=''><li>f</li><li value='7'>g</li><li>h</li><li>i</li></ol>"
      "<ol reversed=''><li>j<ol><li>k</li><li>l</li></ol></li><li>m<ol reversed=''><li>n</li></ol></li></ol>"
      "<ol reversed=''><li>o</li><li class='gone'>p</li><div><li>q</li></div></ol>"
      "<ol reversed='' start='x'><li>r</li><li>s</li></ol><ol start='1' reversed=''><li>t</li><li>u</li><li>v</li></ol>"
      "<ol reversed=''/><ol reversed=''><li>w</li></ol><ul reversed=''><li>x</li><li>y</li></ul></body>");
  EXPECT_EQ(walked.lines,
            "list-item: marker decimal 3 |.\n"
            "list-item: marker decimal 2 |.\n"
            "list-item: marker decimal 1 |.\n"
            // This list has a start.
            "list-item: marker decimal 10 |.\n"
            "list-item: marker decimal 9 |.\n"
            // An item with a value counts as an item, and the next items count
            // down from the value.
            "list-item: marker decimal 4 |.\n"
            "list-item: marker decimal 7 |.\n"
            "list-item: marker decimal 6 |.\n"
            "list-item: marker decimal 5 |.\n"
            // The outer list does not count the items of the nested lists.
            "list-item: marker decimal 2 |.\n"
            "list-item: marker decimal 1 |.\n"
            "list-item: marker decimal 2 |.\n"
            "list-item: marker decimal 1 |.\n"
            "list-item: marker decimal 1 |.\n"
            // The list does not count an item of `display: none`, and counts an
            // item that is deeper in the list.
            "list-item: marker decimal 2 |.\n"
            "list-item: marker decimal 1 |.\n"
            // DocumentBlocks ignores a start that is not a whole number.
            "list-item: marker decimal 2 |.\n"
            "list-item: marker decimal 1 |.\n"
            "list-item: marker decimal 1 |.\n"
            "list-item: marker decimal 0 |.\n"
            "list-item: marker decimal -1 |.\n"
            // The list before this one has no items, and its count of 0 does
            // not affect this list.
            "list-item: marker decimal 1 |.\n"
            // A `ul` is not reversed.
            "list-item: marker disc 1 |.\n"
            "list-item: marker disc 2 |.\n");
  EXPECT_EQ(walked.walks, 2);
  EXPECT_EQ(walked.listsLeftOut, 0U);
}

TEST(DocumentBlocks, NeedsASecondWalkOnlyForAReversedListWithNoStart) {
  EXPECT_EQ(Walk("marker", "", "<body><ol><li>a</li></ol><ol reversed='' start='3'><li>b</li></ol></body>").walks, 1);
  EXPECT_EQ(Walk("marker", "", "<body><ol><li>a</li></ol><div><ol reversed=''><li>b</li></ol></div></body>").walks, 2);
  // DocumentBlocks does not number a list that is too deep to keep.
  EXPECT_EQ(Walk("marker", "", "<body><div><ol reversed=''><li>a</li></ol></div></body>", 2).walks, 1);
}

TEST(DocumentBlocks, CountsTheItemsOfTheFirstReversedListsAndNumbersTheOthersUpFromOne) {
  std::string document = "<body>";
  std::string expected;
  for (std::size_t list = 0; list <= DocumentBlocks::kMostCountedLists; ++list) {
    document += "<ol reversed=''><li>a</li><li>b</li></ol>";
    expected += list < DocumentBlocks::kMostCountedLists
                    ? "list-item: marker decimal 2 |.\nlist-item: marker decimal 1 |.\n"
                    : "list-item: marker decimal 1 |.\nlist-item: marker decimal 2 |.\n";
  }
  document += "</body>";
  const Walked walked = Walk("marker", "", document);
  EXPECT_EQ(walked.lines, expected);
  EXPECT_EQ(walked.listsLeftOut, 1U);
  // A second walk does not count a list that the first walk did not reach.
  const Walked other = Walk("marker", "",
                            "<body><ol reversed=''><li>a</li><li>b</li></ol>"
                            "<ol reversed=''><li>c</li><li>d</li></ol></body>",
                            32, "<body><ol reversed=''><li>a</li><li>b</li></ol></body>");
  EXPECT_EQ(other.lines,
            "list-item: marker decimal 2 |.\nlist-item: marker decimal 1 |.\n"
            "list-item: marker decimal 1 |.\nlist-item: marker decimal 2 |.\n");
  EXPECT_EQ(other.listsLeftOut, 1U);
}

TEST(DocumentBlocks, EndsALineAtABrAndBeginsABlockAtOneWhereNoneIsOpen) {
  EXPECT_EQ(Blocks("none", "br.none { display: none } br.block { display: block; margin: 1em }",
                   "<body><p>one<br/>two<br/><br/>three</p><p><br/>four</p><div><br/></div><br/>"
                   "<p>five<br class='none'/>six<br class='block'/>seven</p><p><br class='none'/></p></body>"),
            "paragraph: | / / /.\n"
            // The `br` begins the block, and the text after it is in the same block.
            "paragraph: | /.\n"
            "paragraph: | /.\n"
            "paragraph: | /.\n"
            // Only the `br` of `display: none` ends no line.
            "paragraph: | /.\n");
}

TEST(DocumentBlocks, MarksWhereALineMayEndAtAWbrInAnOpenBlockOnly) {
  EXPECT_EQ(Blocks("none", "wbr.none { display: none } wbr.block { display: block; margin: 1em }",
                   "<body><p><wbr/>one<wbr/>two <b>three<wbr/></b><wbr class='block'/>four<wbr class='none'/></p>"
                   "<div><wbr/></div><p>five<svg><text>six<wbr/>seven</text></svg>eight</p>"
                   "<p style='display: none'>nine<wbr/></p></body>"),
            // DocumentBlocks ignores the `wbr` before the first text and the
            // `wbr` of `display: none`.
            "paragraph: | ~ ~ ~.\n"
            // It also ignores a `wbr` with no open block and one in a drawing.
            "paragraph: |.\n");
}

TEST(DocumentBlocks, SetsABlocksLinesFromTheNearestEnclosingBlockElement) {
  EXPECT_EQ(Blocks("align size lines indent direction spaces style",
                   "div { text-align: center; line-height: 1.5; text-indent: 2em; font-size: 2em } "
                   "span { text-align: right; line-height: 3; text-indent: 0; font-size: 0.5em } "
                   "p { text-align: left }",
                   "<body><div>one <span>two</span><p>three</p></div><div><span>four</span></div>"
                   "<pre>five <b>six</b></pre><p dir='rtl'>seven</p><span>eight</span></body>"),
            // The `span` does not change the block's lines.
            "paragraph: align center*; size 2000*; lines x1500*; indent 4em* | [2000*] [1000*].\n"
            "paragraph: align left*; size 2000*; lines x1500*; indent 4em* | [2000*].\n"
            "paragraph: align center*; size 2000*; lines x1500*; indent 4em* | [1000*].\n"
            "paragraph: spaces as-written | [mono] [bold mono].\n"
            "paragraph: align left*; direction right-to-left | [plain].\n"
            // Only the body contains this block, so its lines are those of the body.
            "paragraph: | [500*].\n");
}

TEST(DocumentBlocks, AddsTheMarginsAndPaddingOfEveryEnclosingBlockToEachSide) {
  EXPECT_EQ(Blocks("left right",
                   "body { margin: 0 10% } .a { margin: 0 1em 0 2em; padding: 0 3px 0 5px } .b { margin-left: 5% } "
                   ".c { margin-left: auto; margin-right: -1em } span { margin: 0 4em; padding: 0 4em } "
                   ".z { margin: 0; padding: 0 } .big { margin-left: 500em } .small { margin-left: -900em }",
                   "<html><body><p>one</p><div class='a'>two<div class='b'>three <span>four</span></div></div>"
                   "<blockquote>five<ul><li>six</li></ul></blockquote><div class='c'>seven</div>"
                   "<div class='z'>eight<p>nine</p></div><span>ten</span>"
                   "<div class='big'><div class='big'>eleven<div class='small'>twelve</div></div></div></body></html>"),
            // The StyleStack ignores the margins of the body.
            "paragraph: |.\n"
            "paragraph: left 2em+5px*; right 1em+3px* |.\n"
            // The sum has an amount for each unit, and an inline element adds nothing.
            "paragraph: left 2em+5px+5%*; right 1em+3px* |.\n"
            "paragraph: left 40px; right 40px |.\n"
            "list-item: left 80px; right 40px |.\n"
            // `auto` counts as a zero that the book set.
            "paragraph: left 0*; right -1em* |.\n"
            // A zero that the book declares is the book's, also for the blocks inside.
            "paragraph: left 0*; right 0* |.\n"
            "paragraph: left 0*; right 0* |.\n"
            "paragraph: |.\n"
            // DocumentBlocks clamps each amount to 16 bits after each addition.
            "paragraph: left 511.984375em* |.\n"
            "paragraph: left -0.015625em* |.\n");
}

TEST(DocumentBlocks, SpacesABlockByTheLargestOfTheMarginsThatMeetAboveIt) {
  EXPECT_EQ(Blocks("above",
                   ".two { margin: 2em 0 } .three { margin: 3em 0 0 } .px { margin: 20px 0 } .pc { margin: 4% 0 } "
                   ".none { margin: 0 }",
                   "<html><body><div class='two'><div class='three'><p>one</p></div></div><p>two</p><p>three</p>"
                   "<div class='two'>four</div><p class='px'>five</p><p class='pc'>six</p><p class='px'>seven</p>"
                   "<p class='none'>eight</p><p class='none'>nine</p><div>ten</div><div>eleven<span>twelve</span>"
                   "</div></body></html>"),
            // The top margins of an element and of the first element inside it
            // meet, also at the document's start.
            "paragraph: above 3em* |.\n"
            // The largest of the bottom margins of the elements that closed and
            // the next top margin.
            "paragraph: above 2em* |.\n"
            "paragraph: above 1em |.\n"
            "paragraph: above 2em* |.\n"
            "paragraph: above 2em* |.\n"
            // For a page 30 em wide and 16 pixels to the em, 4% is 19.2 pixels,
            // which is less than 20 pixels.
            "paragraph: above 20px* |.\n"
            "paragraph: above 20px* |.\n"
            "paragraph: above 20px* |.\n"
            // If only zero margins meet, the space is the book's if the book
            // declared any of them.
            "paragraph: above 0* |.\n"
            "paragraph: above 0* |.\n"
            "paragraph: |.\n");
}

TEST(DocumentBlocks, AddsANegativeMarginToTheLargestPositiveOneAboveABlock) {
  EXPECT_EQ(Blocks("above", ".up { margin-top: -1em } .far { margin-top: -3em } .down { margin-bottom: 2em }",
                   "<body><div class='up'>zero</div><p>one</p><p class='up'>two</p><div class='far'>"
                   "<p class='up'>three</p></div>"
                   "<div class='down'><p class='down'>four</p></div><div class='far'><div class='up'>five</div></div>"
                   "</body>"),
            // No positive margin meets this negative margin.
            "paragraph: above -1em* |.\n"
            "paragraph: above 1em |.\n"
            "paragraph: above 0* |.\n"
            // Two negative margins meet here, and the more negative counts.
            "paragraph: above -2em* |.\n"
            "paragraph: above 1em |.\n"
            "paragraph: above -1em* |.\n");
}

TEST(DocumentBlocks, AddsPaddingAndKeepsTheMarginsOnEitherSideOfItApart) {
  EXPECT_EQ(Blocks("above",
                   ".pad { margin: 2em 0; padding: 5px 0 7px } .in { margin: 3em 0 } .zero { padding: 0 } "
                   "span { padding: 9em 0; margin: 9em 0 }",
                   "<body><div class='pad'><p class='in'>one</p></div><p>two</p>"
                   "<div class='zero'><p class='in'>three</p></div><span><p class='in'>four</p></span></body>"),
            "paragraph: above 5em+5px* |.\n"
            "paragraph: above 5em+7px* |.\n"
            // A zero padding, or the padding of an inline element, does not
            // separate margins.
            "paragraph: above 3em* |.\n"
            "paragraph: above 3em* |.\n");
}

TEST(DocumentBlocks, MakesNoBlockForAnEmptyElementButLetsItsMarginsMeetThoseAroundIt) {
  EXPECT_EQ(Blocks("above",
                   ".gap { margin: 3em 0 1em } .tall { height: 2em; margin: 1em 0 } .in { height: 10px } "
                   "span { height: 9em }",
                   "<body><p>one</p><div class='gap'></div><p>two</p><div class='gap'> <span> </span></div><p>three</p>"
                   "<div class='tall'></div><p>four</p><div class='tall'>five</div><p>six</p>"
                   "<div class='tall'><div class='in'></div></div><p>seven</p><div class='tall'><span/></div>"
                   "<p>eight</p></body>"),
            "paragraph: above 1em |.\n"
            "paragraph: above 3em* |.\n"
            "paragraph: above 3em* |.\n"
            // The height of an empty element separates margins: 1em above it,
            // 2em of height, and 1em below.
            "paragraph: above 4em* |.\n"
            // The height of an element that is not empty adds no space. If two
            // margins are equal, the first counts, which is the previous
            // paragraph's default here, and the book's in the next block.
            "paragraph: above 1em |.\n"
            "paragraph: above 1em* |.\n"
            // An element is not empty if an element inside it has a height.
            "paragraph: above 2em+10px* |.\n"
            "paragraph: above 4em* |.\n");
  // The space is the book's because the height is.
  EXPECT_EQ(Blocks("above", ".in { height: 10px }", "<body><div>one</div><div class='in'/><div>two</div></body>"),
            "paragraph: |.\nparagraph: above 10px* |.\n");
  // DocumentBlocks ignores a height in percent, so the margins on the two sides
  // of the element meet.
  EXPECT_EQ(Blocks("above", ".in { height: 50%; margin: 1em 0 2em }",
                   "<body><div>one</div><div class='in'/><div>two</div></body>"),
            "paragraph: |.\nparagraph: above 2em* |.\n");
}

TEST(DocumentBlocks, RecordsAPageBreakAfterAnElementAsOneBeforeTheBlockThatFollows) {
  EXPECT_EQ(Blocks("breaks",
                   ".before { page-break-before: always } .after { page-break-after: always } "
                   "span { page-break-before: always }",
                   "<body><p>one</p><div class='before'><div><p>two</p></div><p>three</p></div>"
                   "<p class='after'>four</p><div><div><p>five</p></div></div><div class='after'><p>six</p>"
                   "<p>seven</p></div><div class='after'></div><hr/><p>eight <span>nine</span></p></body>"),
            "paragraph: |.\n"
            // The break is before the element's first block, at any depth.
            "paragraph: breaks page-before |.\n"
            "paragraph: |.\n"
            // `page-break-after: always` also sets keepWithNext to false, as
            // the book's value.
            "paragraph: breaks not-with-next* |.\n"
            "paragraph: breaks page-before |.\n"
            "paragraph: |.\n"
            "paragraph: |.\n"
            // The break after an empty element counts too, and a rule can be
            // the next block.
            "rule: breaks page-before |.\n"
            "paragraph: |.\n");
}

TEST(DocumentBlocks, KeepsABlockWithTheNextAsItsOwnElementIsAndTogetherAsAnyAroundItIs) {
  EXPECT_EQ(Blocks("breaks", ".with { break-after: avoid } .together { break-inside: avoid } h3 { break-after: auto }",
                   "<body><h2>one</h2><h3>two</h3><p class='with together'>three <i>four</i></p>"
                   "<div class='together'><p>five</p>six</div><div class='with'><span>seven</span></div></body>"),
            "heading 2: breaks with-next |.\n"
            "heading 3: breaks not-with-next* |.\n"
            "paragraph: breaks with-next* together |.\n"
            // Every block inside the element is kept together.
            "paragraph: breaks together |.\n"
            "paragraph: breaks with-previous* together |.\n"
            "paragraph: breaks with-next* |.\n");
}

TEST(DocumentBlocks, KeepsABlockWithTheOneBeforeWhereAnElementAroundOneOfThemIsKeptWithTheOther) {
  const std::string_view sheet =
      ".after { break-after: avoid } .before { page-break-before: avoid } .together { break-inside: avoid } "
      "h3 { break-after: auto }";
  // The last block inside an element with `break-after: avoid` is kept with the
  // next block, at any depth.
  EXPECT_EQ(Blocks("breaks", ".line { display: block } .after { break-after: avoid } h3 { break-after: auto }",
                   "<body><h2><span class='line'>one</span><span class='line'>two</span></h2><p>three</p>"
                   "<div class='after'><p>four</p><p>five</p></div><p>six</p><h3><p>seven</p></h3><p>eight</p>"
                   "<div class='after'><div><p>nine</p></div>ten</div><hr/></body>"),
            "heading 2: |.\n"
            "heading 2: |.\n"
            // A heading is kept with the next block by default, so this is not
            // the book's.
            "paragraph: breaks with-previous |.\n"
            "paragraph: |.\n"
            "paragraph: |.\n"
            "paragraph: breaks with-previous* |.\n"
            // The book can override the default.
            "heading 3: |.\n"
            "paragraph: |.\n"
            "paragraph: |.\n"
            // A block directly inside the element records `with-next`, and the
            // next block does not repeat it.
            "paragraph: breaks with-next* |.\n"
            "rule: |.\n");
  // The first block inside an element is kept with what precedes the element.
  EXPECT_EQ(Blocks("breaks", sheet,
                   "<body><p class='before'>one</p><p class='before'>two</p><div class='before'><div><p>three</p>"
                   "</div><p>four</p></div><h2>five</h2><p class='before'>six</p><div class='before'></div><p>seven</p>"
                   "<span class='before'>eight</span></body>"),
            "paragraph: |.\n"
            "paragraph: breaks with-previous* |.\n"
            "paragraph: breaks with-previous* |.\n"
            "paragraph: |.\n"
            "heading 2: breaks with-next |.\n"
            "paragraph: |.\n"
            // An empty element keeps nothing, and the breaks of an inline
            // element do not count.
            "paragraph: |.\n"
            "paragraph: |.\n");
  // Two blocks inside one element with `break-inside: avoid` are kept with each
  // other, at any depth.
  EXPECT_EQ(Blocks("breaks", sheet,
                   "<body><p>one</p><div class='together'>two<div><p>three</p></div><ul><li>four</li><li>five</li></ul>"
                   "</div><p>six</p><div class='together'><p>seven</p></div><div class='together'><p>eight</p></div>"
                   "</body>"),
            "paragraph: |.\n"
            "paragraph: breaks together |.\n"
            "paragraph: breaks with-previous* together |.\n"
            "list-item: breaks with-previous* together |.\n"
            "list-item: breaks with-previous* together |.\n"
            "paragraph: |.\n"
            // Two such elements side by side are not kept with each other.
            "paragraph: breaks together |.\n"
            "paragraph: breaks together |.\n");
  // An empty element between two blocks does not separate them, and an element
  // without a block keeps nothing.
  EXPECT_EQ(Blocks("breaks", sheet,
                   "<body><div class='after'><p>one</p></div><div></div><p>two</p><div class='after'></div><p>three</p>"
                   "</body>"),
            "paragraph: |.\n"
            "paragraph: breaks with-previous* |.\n"
            "paragraph: |.\n");
}

TEST(DocumentBlocks, ReportsWhatIsFloatedAndWhatIsCenteredByItsMargins) {
  EXPECT_EQ(Blocks("floated centred",
                   ".side { float: right } .mid { width: 60%; margin: 0 auto } .left { width: 60%; margin-left: auto } "
                   ".wide { margin: 0 auto } .narrow { width: 60% }",
                   "<body><div class='side'>one<p>two</p></div><p class='mid'>three</p><div class='mid'><p>four</p>five"
                   "</div><p class='left'>six</p><p class='wide'>seven</p><p class='narrow'>eight</p></body>"),
            "paragraph: floated yes |.\n"
            "paragraph: floated yes |.\n"
            "paragraph: centred 60% |.\n"
            // Only a block directly inside a centered element has the width.
            "paragraph: |.\n"
            "paragraph: centred 60% |.\n"
            // The next three elements lack, in this order, an `auto` margin,
            // the width, and both `auto` margins.
            "paragraph: |.\n"
            "paragraph: |.\n"
            "paragraph: |.\n");
}

TEST(DocumentBlocks, PlacesTheBlocksInsideACenteredElementInItsColumn) {
  EXPECT_EQ(
      Blocks("left right centred",
             ".mid { width: 60%; margin: 0 auto } .in { margin: 0 1em 0 2em } .em { width: 20em; margin: 0 auto } "
             ".wide { width: 100%; margin: 0 auto } .pad { width: 50%; margin: 0 auto; padding: 0 10px } "
             ".half { width: 50%; margin: 0 auto }",
             "<body><div class='mid'>one<p>two</p><div><p class='in'>three</p></div></div><p>four</p>"
             "<div class='em'><p>five</p></div><div class='wide'><p>six</p></div>"
             "<div class='pad'><p>seven</p></div><div class='half'><div class='half'><p>eight</p></div></div>"
             "<div class='half'><table><tr><td><p>nine</p></td></tr></table></div>"
             "<table class='half'><tr><td>ten</td></tr></table></body>"),
      // A block directly inside the element records the element's width, and
      // has no added margins.
      "paragraph: left 0*; right 0*; centred 60% |.\n"
      // A width of 60% leaves 40%, half of it on each side.
      "paragraph: left 20%*; right 20%* |.\n"
      "paragraph: left 2em+20%*; right 1em+20%* |.\n"
      "paragraph: |.\n"
      // A width in ems adds nothing, because the free width depends on the
      // page. A width of 100% leaves nothing.
      "paragraph: left 0*; right 0* |.\n"
      "paragraph: left 0*; right 0* |.\n"
      // The padding is part of the 25% on each side.
      "paragraph: left 25%*; right 25%* |.\n"
      // The inner percentage is also of the page's width, so the inner element
      // leaves nothing more.
      "paragraph: left 25%*; right 25%* |.\n"
      // DocumentBlocks adds nothing to blocks in a table.
      "table-cell: left 0*; right 0* |.\n"
      "table-cell: left 0*; right 0* |.\n");
  // The reader sets the page's margins, so the StyleStack ignores those of a
  // centered `body`.
  EXPECT_EQ(
      Blocks("left right centred", "body { width: 80%; margin: 0 auto }", "<html><body>one<p>two</p></body></html>"),
      "paragraph: |.\nparagraph: |.\n");
}

TEST(DocumentBlocks, MarksEachBlockThatBeginsInsideANoteAsANotesText) {
  EXPECT_EQ(Blocks("note", "",
                   "<body><p>A reference<a epub:type='noteref' href='#n1'>1</a>.</p>"
                   "<aside epub:type='footnote' id='n1'><p>one</p><p>two</p></aside>"
                   "<section epub:type='endnotes'><h2>Notes</h2><ol><li epub:type='endnote footnote'><p>three</p>"
                   "</li></ol></section><div role='doc-footnote'>four</div><div role='doc-endnote'>five</div>"
                   "<div x:type=' rearnote\t'>six</div><span epub:type='endnote'>seven</span>"
                   "<div><br epub:type='footnote'/>eight</div></body>"),
            // The reference is not a note's text.
            "paragraph: |.\n"
            "paragraph: note yes |.\n"
            "paragraph: note yes |.\n"
            // A list of notes is not a note, and its heading is not a note's text.
            "heading 2: |.\n"
            "list-item: note yes |.\n"
            // Each role, a `type` with another prefix, and an inline note.
            "paragraph: note yes |.\n"
            "paragraph: note yes |.\n"
            "paragraph: note yes |.\n"
            "paragraph: note yes |.\n"
            // The `br` is the note, and the block begins inside it.
            "paragraph: note yes | /.\n");
  EXPECT_EQ(Blocks("note", "",
                   "<body><div epub:type='Footnote noteref footnotes' role='note doc-endnotes'>one</div>"
                   "<ol type='footnote'><li>two</li></ol><div epub:type='footnote-x'>three</div>"
                   "<section epub:type='note'><h2>A note on sources</h2></section>"
                   "<p>A paragraph <span epub:type='footnote'>with a note inside</span> after it began.</p></body>"),
            // The comparison is case-sensitive, and a `type` without a prefix
            // does not mark a note.
            "paragraph: |.\n"
            "list-item: |.\n"
            "paragraph: |.\n"
            // The word `note` does not mark a note.
            "heading 2: |.\n"
            // A block that began before the note opened is not a note's text.
            "paragraph: |.\n");
  // A block in an element too deep to keep is a note's text only if a kept
  // element is a note.
  EXPECT_EQ(Walk("note", "", "<body><aside epub:type='footnote'><div><p>one</p></div></aside></body>", 2).lines,
            "paragraph: note yes |.\n");
  EXPECT_EQ(Walk("note", "", "<body><div><aside epub:type='footnote'><p>one</p></aside></div></body>", 2).lines,
            "paragraph: |.\n");
}

TEST(DocumentBlocks, ReportsHowDeeplyABlockIsNestedInQuotationsAndLists) {
  EXPECT_EQ(Blocks("quotes lists", "blockquote.inline { display: inline }",
                   "<body><blockquote>one<blockquote><p>two</p></blockquote><ul><li>three<ol><li>four</li></ol></li>"
                   "</ul></blockquote><p>five</p><blockquote class='inline'>six</blockquote>"
                   "<BLOCKQUOTE>seven</BLOCKQUOTE></body>"),
            "paragraph: quotes 1 |.\n"
            "paragraph: quotes 2 |.\n"
            "list-item: quotes 1; lists 1 |.\n"
            "list-item: quotes 1; lists 2 |.\n"
            "paragraph: |.\n"
            // An inline `blockquote` does not count.
            "paragraph: |.\n"
            "paragraph: quotes 1 |.\n");
}

TEST(DocumentBlocks, AppliesAnElementsFirstLetterStyleToItsFirstBlock) {
  EXPECT_EQ(Blocks("letter",
                   "p.drop::first-letter { float: left; font-size: 3em; font-weight: bold } "
                   "div.cap::first-letter { font-variant: small-caps } "
                   "span::first-letter { font-size: 9em }",
                   "<body><p class='drop'>one<br/>two</p><p>three</p><div class='cap'><p>four</p><p>five</p></div>"
                   "<div class='cap'></div><p>six</p><div class='cap'><p class='drop'>seven</p>eight</div>"
                   "<div class='cap'><p class='drop'></p>nine</div><div class='cap'><hr/>ten</div>"
                   "<p><span>eleven</span></p></body>"),
            "paragraph: letter floated 3000* bold* | /.\n"
            "paragraph: |.\n"
            // The style of an enclosing element applies to the first block in
            // that element.
            "paragraph: letter small-caps* |.\n"
            "paragraph: |.\n"
            // The empty element's style does not apply to the next block.
            "paragraph: |.\n"
            // The nearest element with a style decides.
            "paragraph: letter floated 3000* bold* |.\n"
            "paragraph: |.\n"
            // The inner, empty element discarded the style of the outer one.
            "paragraph: |.\n"
            // A rule has no first letter, so the style applies to the text after it.
            "rule: |.\n"
            "paragraph: letter small-caps* |.\n"
            // A first-letter style on an inline element has no effect.
            "paragraph: |.\n");
}

TEST(DocumentBlocks, RecordsThatABlockBeginsFloatedIfItsFirstTextIsInAFloatedInlineElement) {
  EXPECT_EQ(Blocks("begins", ".drop { float: left } div.drop { float: right } br { float: left }",
                   "<body><p><span class='drop'>T</span>he first.</p><p>The <span class='drop'>s</span>econd.</p>"
                   "<p><b><span class='drop'>T</span></b>hird.</p><p><span class='drop'><i>F</i></span>ourth.</p>"
                   "<p><span class='drop'><img/></span>ifth.</p><p><img class='drop'/>ixth.</p>"
                   "<p><span class='drop'></span>Seventh.</p><p><span class='drop'><p>E</p></span>ighth.</p>"
                   "<p><span class='drop'><br/>N</span>inth.</p><div class='drop'>Tenth.</div>"
                   "<p><span class='drop'><span class='drop'>E</span>l</span>eventh.</p><p><br/>Twelfth.</p></body>"),
            "paragraph: begins floated | <.\n"
            // A block was already open.
            "paragraph: |.\n"
            "paragraph: begins floated | <.\n"
            "paragraph: begins floated | <.\n"
            // A picture in a floated element, and a floated picture.
            "paragraph: begins floated | # <.\n"
            "paragraph: begins floated | # <.\n"
            // The floated element is empty.
            "paragraph: |.\n"
            // A block inside the floated element ends before that element does,
            // so nothing reports `<`.
            "paragraph: begins floated |.\n"
            "paragraph: |.\n"
            "paragraph: begins floated | / <.\n"
            // A floated block element makes a floated block instead.
            "paragraph: |.\n"
            // The floated text ends where the outermost floated element ends.
            "paragraph: begins floated | <.\n"
            // `float` has no effect on a `br`.
            "paragraph: | /.\n");
}

TEST(DocumentBlocks, ReportsWhetherTextIsPartOfABlockAndHowItIsStyled) {
  EXPECT_EQ(Blocks("style", ".gone { display: none } i { font-size: 2em }",
                   "<html lang='en'><body> <p> one <b> </b><i>two</i> <span class='gone'>three <b>four</b></span>"
                   " five&#160;</p> <p class='gone'>six</p><p lang='fr'><b>seven</b></p></body></html>"),
            // White space in a block has a style too, and text of `display:
            // none` is not part of the block.
            "paragraph: | [in-en] [bold in-en] [2000* italic in-en] [in-en].\n"
            "paragraph: | [bold in-fr].\n");
}

TEST(DocumentBlocks, TreatsAPictureAsTextThatIsMoreThanWhiteSpace) {
  EXPECT_EQ(Blocks("none", "img.block { display: block } .gone { display: none }",
                   "<body><p>one <img/> two</p><div><img/></div><img/> <img/><img class='block'/>"
                   "<img class='gone'/><p class='gone'><img/></p></body>"),
            "paragraph: | #.\n"
            "paragraph: | #.\n"
            "paragraph: | # #.\n"
            // A picture of `display: block` is a separate block.
            "paragraph: | #.\n");
}

TEST(DocumentBlocks, ShowsOnlyThePicturesOfADrawing) {
  const Walked walked = Walk(
      "none", ".gone { display: none }",
      "<body><p>one <svg><desc>What it shows</desc><text>A <tspan>label</tspan></text><g><image/></g></svg> two</p>"
      "<div><svg:svg><svg:path/></svg:svg></div><p>three <SVG>with<br/>a line end and<hr/>a rule</SVG> four</p>"
      "<svg class='gone'><text>Hidden</text></svg><svg> <svg><image/></svg> </svg>"
      "<div><svg><svg><path/></svg><text>After the drawing in it</text></svg></div><p>five</p></body>");
  EXPECT_EQ(walked.lines,
            // Only the drawing's picture is part of the paragraph.
            "paragraph: | #.\n"
            // A drawing that contains only shapes makes no block. DocumentBlocks
            // leaves out the `br` and the `hr` in the next drawing, but the `hr`
            // is a block element, and ends the paragraph's first block.
            "paragraph: |.\n"
            "paragraph: |.\n"
            // DocumentBlocks shows the picture of a nested drawing. The outer
            // drawing continues after an inner drawing closes.
            "paragraph: | #.\n"
            "paragraph: |.\n");
  // DocumentBlocks counts an outer drawing once with its inner drawings. It does
  // not count the hidden drawing, or the drawing that contains only a picture and
  // white space.
  EXPECT_EQ(walked.drawingsLeftOut, 4U);
  // DocumentBlocks recognizes a drawing that is too deep to keep.
  const Walked deep = Walk("none", "", "<body><div><svg><text>t</text></svg></div></body>", 2);
  EXPECT_EQ(deep.lines, "");
  EXPECT_EQ(deep.drawingsLeftOut, 1U);
}

// The ways in which a book can hide the text of an element while the element
// still affects the blocks. Each test hides the class `gone`.
constexpr std::array<std::string_view, 3> kHidingRules = {".gone { visibility: hidden } ", ".gone { opacity: 0 } ",
                                                          ".gone { font-size: 0 } "};

TEST(DocumentBlocks, BeginsNoBlockAtHiddenTextAndNothingOfItIsPartOfABlock) {
  for (const std::string_view rule : kHidingRules) {
    EXPECT_EQ(Blocks("style", rule,
                     "<body><p class='gone'>one</p><p>two <i class='gone'>three <b>four</b></i> five</p>"
                     "<p><i class='gone'>six</i></p><p><i class='gone'>seven</i><b>eight</b></p>"
                     "<div class='gone'>nine<p>ten</p>eleven<br/>twelve</div></body>"),
              "paragraph: | [plain].\n"
              "paragraph: | [bold].\n")
        << rule;
  }
}

TEST(DocumentBlocks, EndsBlocksAndKeepsTheSpaceAndThePageBreaksOfAHiddenElement) {
  for (const std::string_view rule : kHidingRules) {
    const std::string sheet = std::string(rule) +
                              ".space { margin: 20px 0; padding-top: 4px; height: 100px } .page { page-break-before: "
                              "always } p { margin: 8px 0 }";
    // A hidden element must act as an empty one.
    const std::string_view hidden =
        "<body>one<p class='gone space'>two</p>three<p class='gone page'>four</p><p>five</p></body>";
    const std::string_view empty =
        "<body>one<p class='gone space'></p>three<p class='gone page'></p><p>five</p></body>";
    EXPECT_EQ(Blocks("above breaks", sheet, hidden), Blocks("above breaks", sheet, empty)) << rule;
    EXPECT_EQ(Blocks("above breaks", sheet, hidden),
              "paragraph: |.\n"
              "paragraph: above 144px* |.\n"
              "paragraph: above 8px*; breaks page-before |.\n")
        << rule;
  }
}

TEST(DocumentBlocks, EndsNoLineAndBeginsNoBlockAtAHiddenLineEndOutsideAnOpenBlock) {
  for (const std::string_view rule : kHidingRules) {
    // The first `br` ends a line, as in a browser, where a hidden element keeps
    // its space.
    EXPECT_EQ(Blocks("none", rule,
                     "<body><p>one<br class='gone'/>two<wbr class='gone'/>three</p>"
                     "<p class='gone'>four<br/></p><p><br class='gone'/>five</p></body>"),
              "paragraph: | /.\n"
              "paragraph: |.\n")
        << rule;
  }
}

TEST(DocumentBlocks, ShowsNoPictureOfAHiddenElementButEachOneInTextOfSizeZero) {
  constexpr std::string_view kDocument =
      "<body><p>one<img class='gone'/></p><p class='gone'><img/></p>"
      "<div><svg class='gone'><image/></svg></div><p>two</p></body>";
  EXPECT_EQ(Blocks("none", kHidingRules[0], kDocument), "paragraph: |.\nparagraph: |.\n");
  EXPECT_EQ(Blocks("none", kHidingRules[1], kDocument), "paragraph: |.\nparagraph: |.\n");
  EXPECT_EQ(Blocks("none", kHidingRules[2], kDocument),
            "paragraph: | #.\n"
            "paragraph: | #.\n"
            "paragraph: | #.\n"
            "paragraph: |.\n");
}

TEST(DocumentBlocks, MakesAHiddenRuleARuleWithNoLine) {
  // A hidden `hr` has the same record as an `hr` of `border: none`. A browser
  // draws the line of an `hr` whose text size is zero.
  constexpr std::string_view kDocument = "<body>one<hr class='gone'/>two<div class='gone'><hr/></div>three</body>";
  constexpr std::string_view kNoLine =
      "paragraph: |.\n"
      "rule: line no* |.\n"
      "paragraph: |.\n"
      "rule: line no* |.\n"
      "paragraph: |.\n";
  EXPECT_EQ(Blocks("line", kHidingRules[0], kDocument), kNoLine);
  EXPECT_EQ(Blocks("line", kHidingRules[1], kDocument), kNoLine);
  EXPECT_EQ(Blocks("line", kHidingRules[2], kDocument),
            "paragraph: |.\n"
            "rule: line yes |.\n"
            "paragraph: |.\n"
            "rule: line yes |.\n"
            "paragraph: |.\n");
}

TEST(DocumentBlocks, CountsAHiddenItemInItsListAndShowsNoMarkerForIt) {
  for (const std::string_view rule : kHidingRules) {
    const std::string sheet = std::string(rule) + ".seen { visibility: visible; font-size: 16px }";
    EXPECT_EQ(
        Blocks("marker", sheet,
               "<body><ol><li>one</li><li class='gone'>two</li><li class='gone'/><li><i class='gone'>four</i></li>"
               "<li>five</li></ol></body>"),
        "list-item: marker decimal 1 |.\n"
        // A visible item that contains only hidden text is empty.
        "list-item: marker decimal 4 | /.\n"
        "list-item: marker decimal 5 |.\n")
        << rule;
  }
  // Visible text inside a hidden item is the item's first block. The marker of a
  // hidden item, inner or outer, does not show.
  EXPECT_EQ(Blocks("marker", ".gone { visibility: hidden } .seen { visibility: visible }",
                   "<body><ol><li class='gone'>one <b class='seen'>two</b></li><li class='gone'><ul><li class='seen'>"
                   "three</li></ul></li><li><ul><li class='gone'><b class='seen'>four</b></li></ul></li></ol></body>"),
            "list-item: marker none* 1 |.\n"
            "list-item: marker circle 1 |.\n"
            "list-item: marker none* 1, decimal 3 out 40px |.\n");
}

TEST(DocumentBlocks, KeepsThePlaceOfAHiddenCellInItsTable) {
  for (const std::string_view rule : kHidingRules) {
    EXPECT_EQ(Blocks("cell", rule,
                     "<body><table><tr><td>one</td><td class='gone' rowspan='2'>two</td><td>three</td></tr>"
                     "<tr><td>four</td><td>five</td></tr><tr class='gone'><td>six</td></tr><tr><td>seven</td></tr>"
                     "</table></body>"),
              "table-cell: cell 0 0 0 1x1 d1 |.\n"
              "table-cell: cell 0 0 2 1x1 d1 |.\n"
              "table-cell: cell 0 1 0 1x1 d1 |.\n"
              "table-cell: cell 0 1 2 1x1 d1 |.\n"
              "table-cell: cell 0 3 0 1x1 d1 |.\n")
        << rule;
  }
}

TEST(DocumentBlocks, GivesADropCapToTheFirstTextShown) {
  EXPECT_EQ(Blocks("begins", ".gone { visibility: hidden } .cap { float: left }",
                   "<body><p><span class='cap gone'>O</span>ne</p><p><span class='cap'>T</span>wo</p></body>"),
            "paragraph: |.\n"
            "paragraph: begins floated | <.\n");
  EXPECT_EQ(Blocks("letter", ".gone { visibility: hidden } p::first-letter { float: left }",
                   "<body><p><span class='gone'>1</span>One</p></body>"),
            "paragraph: letter floated plain |.\n");
}

TEST(DocumentBlocks, TakesABlocksSizeFromItsFirstTextWhereItsContainersSizeIsZero) {
  EXPECT_EQ(Blocks("size style", "div { font-size: 0 } .two { font-size: 20px } i { font-size: 1.5em }",
                   "<body><div>one<span class='two'>two <i>three</i></span></div><div class='two'>four</div>"
                   "<div><img/></div></body>"),
            "paragraph: size 1250* | [1250*] [1875* italic].\n"
            "paragraph: size 1250* | [1250*].\n"
            "paragraph: size 0* | #.\n");
}

TEST(DocumentBlocks, CountsADrawingAsLeftOutOnlyWhereSomethingInItWouldBeShown) {
  const Walked walked =
      Walk("none", ".gone { visibility: hidden } .clear { opacity: 0 } .seen { visibility: visible }",
           "<body><svg class='gone'><path/><text>Hidden</text><br/><hr/></svg><svg class='clear'><path/></svg>"
           "<svg><image/><text class='gone'>Hidden</text></svg>"
           "<svg class='gone'><path/><text class='seen'>Shown</text></svg></body>");
  EXPECT_EQ(walked.lines, "paragraph: | #.\n");
  EXPECT_EQ(walked.drawingsLeftOut, 1U);
}

TEST(DocumentBlocks, StillEndsBlocksAndAppliesTheTopMarginOfAnElementDeeperThanItKeeps) {
  const std::string_view sheet = "div { margin: 2em 0; padding: 0 1em } p { margin: 3em 0 }";
  // The `i` is at the depth of the `p` that closed before it, but is inline.
  const std::string_view document =
      "<a><div><div>one<p>two</p>three<i>four</i> more<h2>five</h2></div>six</div>seven</a>";
  EXPECT_EQ(Walk("above left", sheet, document).lines,
            "paragraph: left 2em*; above 2em* |.\n"
            "paragraph: left 2em*; above 3em* |.\n"
            "paragraph: left 2em*; above 3em* |.\n"
            "heading 2: left 2em*; above 1.25em |.\n"
            "paragraph: left 1em*; above 2em* |.\n"
            "paragraph: above 2em* |");
  // With room for two elements, DocumentBlocks does not keep the second `div` or
  // the elements inside it. They still end blocks, and their top margins count.
  // Their sides and bottom margins do not, so a block inside them has the sides
  // of the first `div`.
  EXPECT_EQ(Walk("above left", sheet, document, 2).lines,
            "paragraph: left 1em*; above 2em* |.\n"
            "paragraph: left 1em*; above 3em* |.\n"
            "paragraph: left 1em* |.\n"
            "paragraph: left 1em*; above 1.25em |.\n"
            "paragraph: left 1em* |.\n"
            "paragraph: above 2em* |");
}

TEST(DocumentBlocks, EndsABlockOnlyAsABlockElementOpensMoreThan64LevelsDeeperThanItKeeps) {
  const auto document = [](std::size_t deep) {
    std::string text = "<a>";
    for (std::size_t i = 0; i < deep; ++i) {
      text += "<i>";
    }
    text += "one<div>two</div>three";
    for (std::size_t i = 0; i < deep; ++i) {
      text += "</i>";
    }
    return text + "</a>";
  };
  // DocumentBlocks keeps one element. In the first document, the `div` is the
  // 64th element beyond it. In the second it is the 65th, and does not end the
  // block when it closes, so the text after it is in the same block.
  EXPECT_EQ(Walk("none", "", document(63), 1).lines, "paragraph: |.\nparagraph: |.\nparagraph: |");
  EXPECT_EQ(Walk("none", "", document(64), 1).lines, "paragraph: |.\nparagraph: |");
}

TEST(DocumentBlocks, WithNoMemoryStillBeginsAndEndsBlocksButRecordsOnlyTheSpaceAboveAndARulesLine) {
  const Walked walked = Walk("", "p { margin: 1em 2em; text-align: center } li { font-weight: bold }",
                             "<body><p>one</p><ul><li>two<br/>three</li></ul><hr/><h2>four</h2></body>", 0);
  EXPECT_EQ(walked.lines,
            // Each space is a top margin, because DocumentBlocks keeps no
            // bottom margins. The `h2` is a paragraph, because DocumentBlocks
            // keeps no kinds.
            "paragraph: above 1em* | [plain].\n"
            "paragraph: above 1em | [plain] /.\n"
            "rule: above 0.5em; line yes |.\n"
            "paragraph: above 1.25em | [plain].\n");
}

TEST(DocumentBlocks, TreatsASpaceTabLineFeedReturnOrFormFeedAsWhiteSpace) {
  std::vector<std::uint8_t> memory(StyleStack::kLanguagesBytes + (2 * DocumentBlocks::kLevelBytes));
  DocumentBlocks blocks(memory);
  blocks.Begin();
  BlockChange change = blocks.Text(" \t\n\r\f");
  EXPECT_FALSE(change.begins || change.shown);
  EXPECT_FALSE(blocks.Text("").begins);
  // A no-break space and a vertical tab are text.
  for (const std::string_view text : {"\xC2\xA0", "\v", " \f\rx"}) {
    blocks.Begin();
    change = blocks.Text(text);
    EXPECT_TRUE(change.begins && change.shown) << text;
  }
}

TEST(DocumentBlocks, ResetsEverythingWhenADocumentBegins) {
  std::vector<std::uint8_t> memory(StyleStack::kLanguagesBytes + (2 * DocumentBlocks::kLevelBytes));
  DocumentBlocks blocks(memory);
  blocks.Begin();
  const bn::epub::CssStyle nothing;
  const bn::epub::CssStyle bold = StyleSetting(bn::epub::CssProperty::kFontWeight, bn::epub::CssKeyword::kBold);
  ElementStyle said;
  const auto open = [&](std::string_view name) {
    return blocks.Open(name, bn::epub::XmlAttributes(nullptr), nothing, nothing, said);
  };
  // Leave a list, an item, a block element that is too deep to keep, and margins
  // that wait for the next block.
  open("ol");
  open("li");
  open("blockquote");
  EXPECT_TRUE(blocks.Text("x").begins);
  EXPECT_TRUE(blocks.Record().hasMarker);
  EXPECT_TRUE(blocks.HasBlock());
  EXPECT_TRUE(blocks.Close().ends);
  open("p");

  // Leave other state: a space, a margin, a page break, a first-letter style, a
  // floated element, a hidden element, and an open table cell.
  blocks.Begin();
  for (const std::string_view name : {"table", "tr", "td"}) {
    open(name);
  }
  blocks.Open("div", bn::epub::XmlAttributes(nullptr),
              StyleSetting(bn::epub::CssProperty::kPaddingTop, 10000, bn::epub::CssUnit::kPx), nothing, said);
  blocks.Open("p", bn::epub::XmlAttributes(nullptr),
              StyleSetting(bn::epub::CssProperty::kBreakBefore, bn::epub::CssKeyword::kAlways), bold, said);
  EXPECT_TRUE(said.hasFirstLetter);
  blocks.Open("span", bn::epub::XmlAttributes(nullptr),
              StyleSetting(bn::epub::CssProperty::kFloat, bn::epub::CssKeyword::kLeft), nothing, said);
  blocks.Open("b", bn::epub::XmlAttributes(nullptr),
              StyleSetting(bn::epub::CssProperty::kDisplay, bn::epub::CssKeyword::kNone), nothing, said);
  EXPECT_FALSE(blocks.Text("x").shown);

  // Leave both reasons to keep the next block with the previous block: a closed
  // heading that contains a block, and an open element of `break-before: avoid`.
  blocks.Begin();
  for (const std::string_view name : {"h1", "p"}) {
    open(name);
  }
  EXPECT_TRUE(blocks.Text("x").begins);
  blocks.Close();
  blocks.Close();
  blocks.Open("div", bn::epub::XmlAttributes(nullptr),
              StyleSetting(bn::epub::CssProperty::kBreakBefore, bn::epub::CssKeyword::kAvoid), nothing, said);

  blocks.Begin();
  EXPECT_EQ(blocks.Depth(), 0U);
  EXPECT_FALSE(blocks.HasBlock());
  open("p");
  open("i");
  open("u");
  const BlockChange change = blocks.Text("x");
  EXPECT_TRUE(change.begins);
  EXPECT_TRUE(change.shown);
  // Only the paragraph's own margin is above it.
  EXPECT_EQ(blocks.Record().spaceBefore, (StyleLength{.em = 64, .px = 0, .percent = 0}));
  EXPECT_FALSE(blocks.Record().hasMarker);
  EXPECT_FALSE(blocks.Record().breakBefore);
  EXPECT_FALSE(blocks.Record().keepWithPrevious);
  EXPECT_FALSE(blocks.Record().hasFirstLetter);
  EXPECT_FALSE(blocks.Record().beginsFloated);
  EXPECT_FALSE(blocks.Record().inCell);
  EXPECT_EQ(blocks.Record().kind, BlockKind::kParagraph);
  // The third element is inline, so it ends no block when it closes, although an
  // earlier document had a block element at that depth.
  EXPECT_FALSE(blocks.Close().ends);
  EXPECT_TRUE(blocks.HasBlock());
}

TEST(DocumentBlocks, IgnoresClosingAnElementThatIsNotOpen) {
  std::vector<std::uint8_t> memory(StyleStack::kLanguagesBytes + (2 * DocumentBlocks::kLevelBytes));
  DocumentBlocks blocks(memory);
  blocks.Begin();
  const BlockChange change = blocks.Close();
  EXPECT_FALSE(change.ends || change.begins || change.lineEnds || change.mayEnd || change.floatEnds || change.shown);
  EXPECT_EQ(blocks.Depth(), 0U);
  EXPECT_EQ(blocks.TextNow(), TextStyle{});
  // Text outside any element also begins a block.
  EXPECT_TRUE(blocks.Text("x").begins);
  EXPECT_EQ(blocks.Record().kind, BlockKind::kParagraph);
}

TEST(DocumentBlocks, KeepsNoMoreOpenElementsThanItsLevelLimitOrItsMemoryAllows) {
  std::vector<std::uint8_t> memory(StyleStack::kLanguagesBytes + (300 * DocumentBlocks::kLevelBytes));
  const DocumentBlocks blocks(memory);
  EXPECT_EQ(blocks.Levels(), DocumentBlocks::kMaxLevels);
  std::array<std::uint8_t, StyleStack::kLanguagesBytes + DocumentBlocks::kLevelBytes - 1> small{};
  EXPECT_EQ(DocumentBlocks(small).Levels(), 0U);
  std::array<std::uint8_t, StyleStack::kLanguagesBytes + DocumentBlocks::kLevelBytes> one{};
  EXPECT_EQ(DocumentBlocks(one).Levels(), 1U);
}

TEST(DocumentBlocks, DoesNoMoreWorkThanMostWorkForReturns) {
  std::vector<std::uint8_t> memory(StyleStack::kLanguagesBytes + (4 * DocumentBlocks::kLevelBytes));
  DocumentBlocks blocks(memory);
  blocks.Begin();
  const bn::epub::CssStyle nothing;
  ElementStyle said;
  const auto open = [&](std::string_view name, std::vector<const char*> pairs) {
    pairs.push_back(nullptr);
    blocks.Open(name, bn::epub::XmlAttributes(pairs.data()), nothing, nothing, said);
    return blocks.Work();
  };
  // DocumentBlocks reads an element's attributes once for its style and once to
  // find a note. For a list or an item, it reads them again to find the number. For
  // an `ol`, it stops when it has found both `start` and `reversed`.
  EXPECT_EQ(open("div", {"id", "a", "class", "b"}), 4U);
  EXPECT_EQ(open("ol", {"id", "a", "start", "3", "class", "b"}), 9U);
  EXPECT_EQ(open("li", {"id", "a", "class", "b", "value", "3"}), 9U);
  // It stops reading for a note at the attribute that marks one.
  EXPECT_EQ(open("div", {"role", "doc-footnote", "id", "a", "class", "b"}), 3U + 1U);
  blocks.Close();
  // DocumentBlocks reads text up to the first character that is not white space.
  // If a block begins, it also examines each open element that it keeps.
  blocks.Text("   ");
  EXPECT_EQ(blocks.Work(), 3U);
  blocks.Text("  x  yz");
  EXPECT_EQ(blocks.Work(), 3U + 3U);
  // In an open block, it examines no element.
  blocks.Text("  x  yz");
  EXPECT_EQ(blocks.Work(), 3U);
  blocks.Close();
  EXPECT_EQ(blocks.Work(), 0U);
  // The two open elements also contain the previous block, and DocumentBlocks
  // examines the inner one again.
  blocks.Picture();
  EXPECT_EQ(blocks.Work(), 2U + 1U);
  // In a table, the work also includes all the columns for a row group, the
  // columns that a cell skips or occupies, and one for each span. If a block
  // begins, it includes each open table.
  blocks.Begin();
  open("table", {});
  EXPECT_EQ(open("tbody", {}), DocumentBlocks::kMostTableColumns);
  open("tr", {});
  EXPECT_EQ(open("td", {"colspan", "64", "rowspan", "2"}), 2U + 2U + 2U + DocumentBlocks::kMostTableColumns);
  blocks.Close();
  open("tr", {});
  EXPECT_EQ(open("td", {}), DocumentBlocks::kMostTableColumns + 2U + 0U);
  blocks.Text("x");
  EXPECT_EQ(blocks.Work(), 1U + 4U + 1U);
  const std::uint32_t tables = (2 * DocumentBlocks::kMostTableColumns) + DocumentBlocks::kMostOpenTables;
  EXPECT_EQ(DocumentBlocks::MostWorkFor(3, 0, 4), StyleStack::MostWorkFor(3) + 3 + 3 + 4 + 1 + tables);
  EXPECT_EQ(DocumentBlocks::MostWorkFor(0, 7, 4), StyleStack::MostWorkFor(0) + 7 + 4 + 1 + tables);
}

TEST(DocumentBlocks, NamesTheKindsOfBlock) {
  EXPECT_STREQ(bn::epub::BlockKindName(BlockKind::kParagraph), "paragraph");
  EXPECT_STREQ(bn::epub::BlockKindName(BlockKind::kHeading), "heading");
  EXPECT_STREQ(bn::epub::BlockKindName(BlockKind::kListItem), "list-item");
  EXPECT_STREQ(bn::epub::BlockKindName(BlockKind::kRule), "rule");
  EXPECT_STREQ(bn::epub::BlockKindName(BlockKind::kTableCell), "table-cell");
}

}  // namespace
