#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "bundle_builder.h"
#include "display_fakes.h"
#include "draw/font.h"
#include "epub/css.h"
#include "epub/segment.h"
#include "epub/style_values.h"
#include "layout/reading_choices.h"
#include "reader/book_viewer.h"
#include "viewer_fixture.h"

// How the book viewer places a page's text: margins, alignment, faces, markers,
// rules, and lines under and through text.

namespace {

using bn::core::Button;
using bn::epub::BlockStyle;
using bn::epub::RunStyle;
using bn::layout::ChapterPlace;
using bn::reader::BookViewer;
using bn::test::BookBlock;
using bn::test::BookChapter;
using bn::test::BookParagraph;
using bn::test::BookStyle;
using bn::test::BookText;
using bn::test::FakeDisplay;
using bn::test::viewer::Aligned;
using bn::test::viewer::Ems;
using bn::test::viewer::Fixture;
using bn::test::viewer::HeightIn;
using bn::test::viewer::InCell;
using bn::test::viewer::kMargin;
using bn::test::viewer::kMono;
using bn::test::viewer::kMostIndent;
using bn::test::viewer::kMostMargin;
using bn::test::viewer::kRegular;
using bn::test::viewer::kSans;
using bn::test::viewer::kSerif;
using bn::test::viewer::OwnPicture;
using bn::test::viewer::RunOf;
using bn::test::viewer::Short;
using bn::test::viewer::TopOfLine;
using bn::test::viewer::WidthIn;
using Op = FakeDisplay::Op;
using State = BookViewer::State;

TEST(BookViewer, ShowsTheFirstPageOfTheFirstBookInTheFacesOfTheImage) {
  Fixture fixture;
  fixture.Book("b-second", {Short(1)});
  fixture.Book("a-first", {{.imported = true, .blocks = {BookParagraph("xz zx")}}});
  fixture.Start();
  ASSERT_EQ(fixture.viewer->CurrentState(), State::kReady);
  fixture.Settle();

  EXPECT_EQ(fixture.viewer->Books(), (std::vector<std::string>{"a-first.epub", "b-second.epub"}));
  EXPECT_EQ(fixture.viewer->Book(), 0U);
  EXPECT_EQ(fixture.viewer->Shown(), 1U);
  EXPECT_TRUE(fixture.viewer->HasPage());
  EXPECT_EQ(fixture.viewer->Size(), 30);
  EXPECT_EQ(fixture.viewer->Role(), bn::draw::FaceRole::kSerif);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
  EXPECT_EQ(fixture.viewer->Next(), (ChapterPlace{.block = 1, .into = 0}));
  // From the margin, a letter advances the pen 15 pixels and a space 8.
  EXPECT_EQ(fixture.LeftsAt(TopOfLine(0)), (std::vector<int>{24, 39, 62, 77}));
  ASSERT_EQ(fixture.viewer->Glyphs().size(), 4U);
  for (const BookViewer::Placed& placed : fixture.viewer->Glyphs()) {
    EXPECT_EQ(placed.width, WidthIn(kRegular, 30));
    EXPECT_EQ(placed.height, HeightIn(kSerif, 30));
  }
  // The viewer shows the page with a full refresh and no gray pass, because
  // every pixel of these letters has full ink.
  EXPECT_EQ(fixture.display.Count(Op::kRefresh), 1U);
  EXPECT_EQ(fixture.display.Count(Op::kGrayRefresh), 0U);
  EXPECT_FALSE(fixture.viewer->GrayShown());
  EXPECT_TRUE(fixture.Said("book: a-first.epub: 1 chapter, its body serif; laid out in the serif at 30 px"));
  EXPECT_EQ(fixture.PagesSaid(), (std::vector<std::string>{"chapter 1 at 0+0"}));
  // The ink is on the panel where the glyphs were placed: full ink at the
  // first letter's corner, and paper beside the margin.
  EXPECT_EQ(fixture.display.LevelAt(24, static_cast<std::size_t>(TopOfLine(0))), 0);
  EXPECT_EQ(fixture.display.LevelAt(23, static_cast<std::size_t>(TopOfLine(0))), 3);
}

TEST(BookViewer, InsetsItsPagesFromThePanelsEdgesByItsMargin) {
  // "xxxx xxxx xxxx" is 196 pixels wide. It needs two lines in the 192 that a
  // margin of 24 leaves of the panel's 240, and one line in the 224 that a
  // margin of 8 leaves or in the 240 of no margin. A page has as many lines of
  // 36 as fit in the panel's 400 less the margin above and below.
  struct Wanted {
    std::uint16_t margin = 0;
    int lines = 0;            // Of the paragraph.
    std::size_t perPage = 0;  // Of the page.
  };
  for (const Wanted& wanted : {Wanted{24, 2, 9}, Wanted{8, 1, 10}, Wanted{0, 1, 11}}) {
    Fixture fixture;
    fixture.margin = wanted.margin;
    BookChapter chapter = Short(12);
    chapter.blocks.insert(chapter.blocks.begin(), BookParagraph("xxxx xxxx xxxx"));
    fixture.Book("book", {chapter});
    fixture.Start();
    fixture.Settle();
    const int margin = wanted.margin;
    EXPECT_EQ(fixture.viewer->Margin(), wanted.margin);
    EXPECT_EQ(fixture.viewer->Lines().size(), wanted.perPage) << margin;
    EXPECT_EQ(fixture.LeftsAt(TopOfLine(0, margin)).front(), margin) << margin;
    EXPECT_EQ(fixture.LeftsAt(TopOfLine(wanted.lines, margin)), (std::vector<int>{margin, margin + 15})) << margin;
    // Nothing on the panel in the margin above the text or to its left.
    for (const BookViewer::Placed& placed : fixture.viewer->Glyphs()) {
      EXPECT_GE(placed.x, margin);
      EXPECT_GE(placed.y, margin);
    }
  }
}

TEST(BookViewer, LimitsItsMarginToAQuarterOfThePanelsNarrowerSide) {
  static_assert(BookViewer::MostMargin(480, 800) == 120);
  Fixture fixture;
  fixture.margin = 200;
  fixture.Book("book", {Short(1)});
  fixture.Start();
  EXPECT_EQ(fixture.viewer->Margin(), 60);
  fixture.Settle();
  EXPECT_EQ(fixture.LeftsAt(TopOfLine(0, 60)), (std::vector<int>{60, 75}));
}

TEST(BookViewer, BeginsLinesAtTheBlocksMarginAndIndentsTheFirstLine) {
  Fixture fixture;
  BlockStyle style;
  style.has = bn::epub::kBlockMarginLeft | bn::epub::kBlockIndent;
  style.marginLeft = Ems(32);  // Half the size the reader chose: 15 pixels.
  style.indent = Ems(26);      // 12.
  ASSERT_LE(15, kMostMargin);
  ASSERT_LE(12, kMostIndent);
  // Lines 177 pixels wide, and the first 165: each holds two words of 60 and a
  // space of 8.
  fixture.Book("book", {{.imported = true, .blocks = {BookParagraph("xxxx xxxx xxxx xxxx", style)}}});
  fixture.Start();
  fixture.Settle();
  EXPECT_EQ(fixture.LeftsAt(TopOfLine(0)), (std::vector<int>{51, 66, 81, 96, 119, 134, 149, 164}));
  EXPECT_EQ(fixture.LeftsAt(TopOfLine(1)), (std::vector<int>{39, 54, 69, 84, 107, 122, 137, 152}));
}

TEST(BookViewer, AlignsLinesLeftRightOrCenterAsTheirBlockSpecifies) {
  Fixture fixture;
  // A line of 30 pixels on a page 192 wide.
  fixture.Book("book", {{.imported = true,
                         .blocks = {BookParagraph("xx", Aligned(bn::epub::StyleAlign::kCenter)),
                                    BookParagraph("xx", Aligned(bn::epub::StyleAlign::kRight)),
                                    BookParagraph("xx", Aligned(bn::epub::StyleAlign::kLeft)),
                                    BookParagraph("xx", Aligned(bn::epub::StyleAlign::kEnd)),
                                    BookParagraph("xx", Aligned(bn::epub::StyleAlign::kStart))}}});
  fixture.Start();
  fixture.Settle();
  EXPECT_EQ(fixture.LeftsAt(TopOfLine(0)), (std::vector<int>{105, 120}));
  EXPECT_EQ(fixture.LeftsAt(TopOfLine(1)), (std::vector<int>{186, 201}));
  EXPECT_EQ(fixture.LeftsAt(TopOfLine(2)), (std::vector<int>{24, 39}));
  EXPECT_EQ(fixture.LeftsAt(TopOfLine(3)), (std::vector<int>{186, 201}));
  EXPECT_EQ(fixture.LeftsAt(TopOfLine(4)), (std::vector<int>{24, 39}));
}

TEST(BookViewer, DrawsTheLinesOfARowOfATableInTheirCells) {
  Fixture fixture;
  // Two columns on a page 192 wide, with half the reader's size of 30 between
  // them: 88 pixels each, and the second 103 in from the margin. A cell's line
  // stands in its cell where its block's alignment puts it.
  fixture.Book("book", {{.imported = true,
                         .blocks = {BookParagraph("xx", InCell(0, 0)), BookParagraph("xx", InCell(0, 1)),
                                    BookParagraph("xx", InCell(1, 0, Aligned(bn::epub::StyleAlign::kCenter))),
                                    BookParagraph("xx", InCell(1, 1, Aligned(bn::epub::StyleAlign::kRight))),
                                    BookParagraph("xx")}}});
  fixture.Start();
  fixture.Settle();
  EXPECT_EQ(fixture.LeftsAt(TopOfLine(0)), (std::vector<int>{24, 39, 127, 142}));
  EXPECT_EQ(fixture.LeftsAt(TopOfLine(1)), (std::vector<int>{53, 68, 185, 200}));
  EXPECT_EQ(fixture.LeftsAt(TopOfLine(2)), (std::vector<int>{24, 39}));
}

TEST(BookViewer, JustifiesEveryLineOfAJustifiedBlockButTheLast) {
  Fixture fixture;
  // "xx xx xx xxxx" is 174 pixels wide, with three gaps between its words, and
  // the viewer spreads the 18 pixels left over among them. The last line stays
  // as it is, though it has a gap between words too.
  fixture.Book("book", {{.imported = true,
                         .blocks = {BookParagraph("xx xx xx xxxx xxxx xx", Aligned(bn::epub::StyleAlign::kJustify))}}});
  fixture.justification = bn::layout::Justification::kAsTheBook;
  fixture.Start();
  fixture.Settle();
  EXPECT_EQ(fixture.LeftsAt(TopOfLine(0)), (std::vector<int>{24, 39, 68, 83, 112, 127, 156, 171, 186, 201}));
  EXPECT_EQ(fixture.LeftsAt(TopOfLine(1)), (std::vector<int>{24, 39, 54, 69, 92, 107}));
}

TEST(BookViewer, SetsLinesRaggedUnlessTheReaderChoosesOtherwise) {
  Fixture fixture;
  // The paragraph above, which the book justifies, and one whose alignment the
  // book does not specify.
  fixture.Book("book", {{.imported = true,
                         .blocks = {BookParagraph("xx xx xx xxxx xxxx xx", Aligned(bn::epub::StyleAlign::kJustify)),
                                    BookParagraph("xx xx xx xxxx xxxx xx")}}});
  fixture.Start();
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->Justification(), bn::layout::Justification::kRagged);
  // Ragged: neither is spread.
  const std::vector<int> ragged{24, 39, 62, 77, 100, 115, 138, 153, 168, 183};
  EXPECT_EQ(fixture.LeftsAt(TopOfLine(0)), ragged);
  EXPECT_EQ(fixture.LeftsAt(TopOfLine(2)), ragged);

  // Justified: both are.
  Fixture justified;
  justified.Book("book", {{.imported = true,
                           .blocks = {BookParagraph("xx xx xx xxxx xxxx xx", Aligned(bn::epub::StyleAlign::kJustify)),
                                      BookParagraph("xx xx xx xxxx xxxx xx")}}});
  justified.justification = bn::layout::Justification::kJustified;
  justified.Start();
  justified.Settle();
  const std::vector<int> spread{24, 39, 68, 83, 112, 127, 156, 171, 186, 201};
  EXPECT_EQ(justified.LeftsAt(TopOfLine(0)), spread);
  EXPECT_EQ(justified.LeftsAt(TopOfLine(2)), spread);
}

TEST(BookViewer, JustifiesLinesAsChosenInTheMenuAndOpensTheBookChosenThere) {
  Fixture fixture;
  fixture.Book("a-book",
               {{.imported = true,
                 .blocks = {BookParagraph("xx xx xx xxxx xxxx xx", Aligned(bn::epub::StyleAlign::kJustify))}}});
  fixture.Book("b-book", {Short(1)});
  fixture.Start();
  fixture.Settle();
  ASSERT_EQ(fixture.viewer->Book(), 0U);
  const std::vector<int> ragged{24, 39, 62, 77, 100, 115, 138, 153, 168, 183};
  const std::vector<int> spread{24, 39, 68, 83, 112, 127, 156, 171, 186, 201};
  EXPECT_EQ(fixture.LeftsAt(TopOfLine(0)), ragged);

  // As the book specifies: the viewer draws the same page again once the menu
  // is closed.
  ASSERT_TRUE(fixture.Choose({"Alignment", "As in the book"}));
  EXPECT_EQ(fixture.viewer->Justification(), bn::layout::Justification::kAsTheBook);
  EXPECT_EQ(fixture.viewer->Book(), 0U);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
  EXPECT_EQ(fixture.LeftsAt(TopOfLine(0)), spread);
  EXPECT_TRUE(fixture.Said("book: lines justified: as in the book"));
  ASSERT_TRUE(fixture.Choose({"Alignment", "Justified"}));
  EXPECT_EQ(fixture.viewer->Justification(), bn::layout::Justification::kJustified);
  EXPECT_TRUE(fixture.Said("book: lines justified: justified"));
  ASSERT_TRUE(fixture.Choose({"Alignment", "Left"}));
  EXPECT_EQ(fixture.viewer->Justification(), bn::layout::Justification::kRagged);
  EXPECT_TRUE(fixture.Said("book: lines justified: ragged"));
  EXPECT_EQ(fixture.LeftsAt(TopOfLine(0)), ragged);

  // The viewer opens a book chosen in the menu, and justifies it as before.
  ASSERT_TRUE(fixture.Choose({"Books", "b-book"}));
  EXPECT_EQ(fixture.viewer->Book(), 1U);
  EXPECT_EQ(fixture.viewer->Justification(), bn::layout::Justification::kRagged);
}

TEST(BookViewer, ShowsAHyphenWhereALineEndsInsideAWord) {
  Fixture fixture;
  // The first line has room for a word of four letters and six more
  // letters with a hyphen after them, and not for all eleven.
  fixture.Book("book", {{.imported = true, .blocks = {BookParagraph("xxxx hyphenation")}}});
  fixture.Start();
  fixture.Settle();
  ASSERT_EQ(fixture.viewer->Lines().size(), 2U);
  EXPECT_TRUE(fixture.viewer->Lines()[0].Is(bn::layout::kLineHyphen));
  // The hyphen is five pixels by two, after the sixth letter: 68 pixels of
  // the first word and its space, and 90 of letters.
  const std::span<const BookViewer::Placed> glyphs = fixture.viewer->Glyphs();
  ASSERT_EQ(glyphs.size(), 16U);
  EXPECT_EQ(glyphs[10].width, 5);
  EXPECT_EQ(glyphs[10].height, 2);
  EXPECT_EQ(glyphs[10].x, 24 + 68 + 90);
  EXPECT_EQ(glyphs[10].y + glyphs[10].height, kMargin + 26);
  EXPECT_EQ(glyphs[11].x, 24);
  EXPECT_EQ(fixture.LeftsAt(TopOfLine(1)).size(), 5U);
}

TEST(BookViewer, HyphenatesOnlyTextInALanguageThatHasABuiltInTable) {
  // Whether the first line ends inside a word, in a paragraph whose first line
  // has room for a word of four letters and six more letters with a hyphen
  // after them, but not for all eleven. The text is in the book's own language,
  // or in the chapter's language `tag` where one is given.
  const auto broken = [](std::string_view book, std::string_view tag, std::string_view fallback = "en") {
    Fixture fixture;
    fixture.defaultLanguage = fallback;
    BookChapter chapter;
    BookBlock block;
    if (!tag.empty()) {
      chapter.languages.emplace_back(tag);
      block.pieces.push_back(BookStyle(RunStyle{.language = 1}));
    }
    block.pieces.push_back(BookText("xxxx hyphenation"));
    chapter.blocks.push_back(block);
    fixture.Book("book", {chapter}, 700, {}, book);
    fixture.Start();
    fixture.Settle();
    EXPECT_EQ(fixture.viewer->Lines().size(), 2U) << book << " " << tag;
    return !fixture.viewer->Lines().empty() && fixture.viewer->Lines()[0].Is(bn::layout::kLineHyphen);
  };
  EXPECT_TRUE(broken("en-GB", ""));
  EXPECT_TRUE(broken("EN", ""));
  EXPECT_FALSE(broken("de", ""));
  EXPECT_TRUE(broken("", "")) << "a book that names no language, in the default one";
  EXPECT_FALSE(broken("", "", "de")) << "a book that names no language, with German the default";
  EXPECT_TRUE(broken("eng", "")) << "the three-letter code";
  EXPECT_TRUE(broken("de", "en-us"));
  EXPECT_FALSE(broken("en", "fr"));
  EXPECT_FALSE(broken("", "la"));
}

TEST(BookViewer, ReassignsEachRunItsFaceOnAPageWithMoreFacesThanTheSettingHasNumbers) {
  Fixture fixture;
  // Three blocks of four faces each, where the face setting assigns at most
  // eight face numbers at once. By the time the pager has laid out the third
  // block, the first block's faces no longer hold their numbers, and the drawer
  // draws the page from the first block again.
  BookBlock large;
  BookBlock small;
  small.style.has = bn::epub::kBlockSize;
  small.style.size = 667;
  for (std::uint16_t bits = 0; bits < 4; ++bits) {
    large.pieces.push_back(BookStyle(RunOf(bits)));
    large.pieces.push_back(BookText("x "));
    small.pieces.push_back(BookStyle(RunOf(bits)));
    small.pieces.push_back(BookText("x "));
  }
  BookBlock others;
  others.pieces = {BookStyle(RunOf(0, bn::epub::CssFamilyClass::kSans)), BookText("x "),
                   BookStyle(RunOf(0, bn::epub::CssFamilyClass::kMono)), BookText("x "),
                   BookStyle(RunOf(0, bn::epub::CssFamilyClass::kSans)), BookText("x")};
  BookBlock smallOthers = others;
  smallOthers.style = small.style;
  fixture.Book("book", {{.imported = true, .blocks = {large, small, others, smallOthers}}});
  fixture.Start();
  fixture.Settle();
  const std::span<const BookViewer::Placed> glyphs = fixture.viewer->Glyphs();
  ASSERT_EQ(glyphs.size(), 14U);
  for (std::uint8_t style = 0; style < 4; ++style) {
    EXPECT_EQ(glyphs[style].width, WidthIn(style, 30)) << int{style};
    EXPECT_EQ(glyphs[style].height, HeightIn(kSerif, 30)) << int{style};
    EXPECT_EQ(glyphs[4U + style].width, WidthIn(style, 20)) << int{style};
    EXPECT_EQ(glyphs[4U + style].height, HeightIn(kSerif, 20)) << int{style};
  }
  EXPECT_EQ(glyphs[8].height, HeightIn(kSans, 30));
  EXPECT_EQ(glyphs[9].height, HeightIn(kMono, 30));
  EXPECT_EQ(glyphs[10].height, HeightIn(kSans, 30));
  EXPECT_EQ(glyphs[11].height, HeightIn(kSans, 20));
  EXPECT_EQ(glyphs[12].height, HeightIn(kMono, 20));
  EXPECT_EQ(glyphs[13].height, HeightIn(kSans, 20));
  EXPECT_EQ(fixture.viewer->Setting().RunsGivenUp(), 0U);
  EXPECT_EQ(fixture.viewer->Setting().RunsNotHeld(), 0U);
}

TEST(BookViewer, SetsEachRunInTheFaceItsStyleSpecifies) {
  Fixture fixture;
  BookBlock block;
  block.pieces = {BookText("x "), BookStyle(RunOf(bn::epub::kTextItalic)),
                  BookText("x "), BookStyle(RunOf(bn::epub::kTextBold)),
                  BookText("x "), BookStyle(RunOf(0, bn::epub::CssFamilyClass::kSans)),
                  BookText("x "), BookStyle(RunOf(0, bn::epub::CssFamilyClass::kMono)),
                  BookText("x "), BookStyle(RunOf(0)),
                  BookText("x")};
  // A heading two thirds the size: the step at 20.
  BookBlock small = BookParagraph("x");
  small.style.has = bn::epub::kBlockSize;
  small.style.size = 667;
  fixture.Book("book", {{.imported = true, .blocks = {block, small}}});
  fixture.Start();
  fixture.Settle();
  const std::span<const BookViewer::Placed> glyphs = fixture.viewer->Glyphs();
  ASSERT_EQ(glyphs.size(), 7U);
  const auto face = [&glyphs](std::size_t at) { return std::pair<int, int>(glyphs[at].width, glyphs[at].height); };
  EXPECT_EQ(face(0), std::make_pair(WidthIn(kRegular, 30), HeightIn(kSerif, 30)));
  EXPECT_EQ(face(1), std::make_pair(WidthIn(bn::draw::kItalic, 30), HeightIn(kSerif, 30)));
  EXPECT_EQ(face(2), std::make_pair(WidthIn(bn::draw::kBold, 30), HeightIn(kSerif, 30)));
  EXPECT_EQ(face(3), std::make_pair(WidthIn(kRegular, 30), HeightIn(kSans, 30)));
  EXPECT_EQ(face(4), std::make_pair(WidthIn(kRegular, 30), HeightIn(kMono, 30)));
  EXPECT_EQ(face(5), std::make_pair(WidthIn(kRegular, 30), HeightIn(kSerif, 30)));
  EXPECT_EQ(face(6), std::make_pair(WidthIn(kRegular, 20), HeightIn(kSerif, 20)));
  // Every letter stands on the first line's baseline, whatever its face. The
  // small one stands on its own line's baseline, at 24 pixels a line: the
  // ascent of 16 below the line's top, plus half of the 3 left over.
  for (std::size_t i = 0; i < 6; ++i) {
    EXPECT_EQ(glyphs[i].y + glyphs[i].height, kMargin + 26) << i;
  }
  EXPECT_EQ(glyphs[6].y + glyphs[6].height, kMargin + 36 + 17);
}

TEST(BookViewer, DrawsLowercaseLettersOfSmallCapsTextAsTheFacesSmallCapitals) {
  Fixture fixture;
  BookBlock block;
  block.pieces = {BookText("x "), BookStyle(RunOf(bn::epub::kTextSmallCaps)), BookText("xy "),
                  BookStyle(RunOf(bn::epub::kTextSmallCaps, bn::epub::CssFamilyClass::kMono)), BookText("x")};
  fixture.Book("book", {{.imported = true, .blocks = {block}}});
  fixture.Start();
  fixture.Settle();
  const std::span<const BookViewer::Placed> glyphs = fixture.viewer->Glyphs();
  ASSERT_EQ(glyphs.size(), 4U);
  // An x as written. In small capitals, the face's small capital x, and a y as
  // written, because the face has no small capital y. In the monospace face,
  // which has no small capitals either, an x.
  EXPECT_EQ(glyphs[0].width, WidthIn(kRegular, 30));
  EXPECT_EQ(glyphs[1].width, WidthIn(kRegular, 30) + 4);
  EXPECT_EQ(glyphs[2].width, WidthIn(kRegular, 30));
  EXPECT_EQ(glyphs[3].width, WidthIn(kRegular, 30));
  EXPECT_EQ(glyphs[3].height, HeightIn(kMono, 30));
}

TEST(BookViewer, DrawsRaisedTextAboveTheBaselineAndLoweredTextBelowIt) {
  Fixture fixture;
  BookBlock block;
  block.pieces = {BookText("x "), BookStyle(RunOf(bn::epub::kTextRaised)),
                  BookText("x "), BookStyle(RunOf(bn::epub::kTextLowered)),
                  BookText("x "), BookStyle(RunOf(0)),
                  BookText("x")};
  fixture.Book("book", {{.imported = true, .blocks = {block}}});
  fixture.Start();
  fixture.Settle();
  const std::span<const BookViewer::Placed> glyphs = fixture.viewer->Glyphs();
  ASSERT_EQ(glyphs.size(), 4U);
  // At the step of 30, raised text is a third of the step and a pixel up, and
  // lowered text a fifth and a pixel down. The text after them is on the
  // baseline again.
  EXPECT_EQ(glyphs[0].y + glyphs[0].height, kMargin + 26);
  EXPECT_EQ(glyphs[1].y + glyphs[1].height, kMargin + 26 - 11);
  EXPECT_EQ(glyphs[2].y + glyphs[2].height, kMargin + 26 + 7);
  EXPECT_EQ(glyphs[3].y + glyphs[3].height, kMargin + 26);
}

// How far in an item of a list is: 40 of a book's pixels are 75 at 30, as far
// as the spacing limits let a margin reach.
constexpr int kItemMargin = std::min(75, kMostMargin);

// The record of the first block of an item of a list, with `marker` and the
// item's number, and a left margin of 40 of a book's pixels.
BlockStyle ItemStyle(bn::epub::StyleMarker marker, std::uint32_t number) {
  BlockStyle style;
  style.has = bn::epub::kBlockMarker | bn::epub::kBlockMarginLeft;
  style.marginLeft.px = 320;
  style.marker = std::to_underlying(marker);
  style.markerNumber = number;
  return style;
}

TEST(BookViewer, PlacesAnItemsMarkerASpaceBeforeItsFirstLineOnItsBaseline) {
  Fixture fixture;
  fixture.Book("book",
               {{.imported = true, .blocks = {BookParagraph("xx", ItemStyle(bn::epub::StyleMarker::kDecimal, 7))}}});
  fixture.Start();
  fixture.Settle();
  const std::span<const BookViewer::Placed> glyphs = fixture.viewer->Glyphs();
  ASSERT_EQ(glyphs.size(), 4U);
  // "7.", for whose characters the test faces have no glyphs, so each is the
  // faces' mark for a missing glyph, 10 pixels wide. Then a space, a quarter of
  // 30 rounded to the nearest pixel, and then the line.
  EXPECT_EQ(glyphs[2].x, kMargin + kItemMargin);
  EXPECT_EQ(glyphs[1].x, kMargin + kItemMargin - 8 - 10);
  EXPECT_EQ(glyphs[0].x, kMargin + kItemMargin - 8 - 20);
  for (std::size_t i = 0; i < glyphs.size(); ++i) {
    EXPECT_EQ(glyphs[i].y + glyphs[i].height, kMargin + 26) << i;
  }
}

TEST(BookViewer, PlacesTheMarkersOfOuterItemsOnTheSameLineEachOutsideItsOwnItem) {
  // An item nested directly in an item, on a page of 160 with a margin of 40:
  // its margin of 40 of a book's pixels is held at 24, and the outer item's,
  // 40 further out, is none. "3." ends a space before the line, which begins at
  // 64, and "1." a space before "3.", which reaches further out than the outer
  // item's side at 40. Each mark is 10 wide, and a space is 8.
  BlockStyle item = ItemStyle(bn::epub::StyleMarker::kDecimal, 3);
  item.outerMarkers = 1;
  item.outer[0] = {.marker = std::to_underlying(bn::epub::StyleMarker::kDecimal),
                   .number = 1,
                   .offset = {.em = 0, .px = 320, .percent = 0}};
  Fixture fixture;
  fixture.margin = 40;
  fixture.Book("book", {{.imported = true, .blocks = {BookParagraph("xx", item)}}});
  fixture.Start();
  fixture.Settle();
  std::vector<int> lefts;
  for (const BookViewer::Placed& placed : fixture.viewer->Glyphs()) {
    lefts.push_back(placed.x);
  }
  EXPECT_EQ(lefts, (std::vector<int>{36, 46, 8, 18, 64, 79}));
}

TEST(BookViewer, MovesAnItemInWhereItsMarkerWouldOtherwisePassThePanelsEdge) {
  // "12.", three marks of 10, and a space of 8, before an item that the book
  // assigns no margin: 38 pixels to the left of its lines, more than either
  // margin has. The face setting moves the item's lines in so that the marker
  // begins at the panel's edge, whatever the margin. The lines then begin 38
  // pixels in and are 194 or 178 wide, and the item fills two of them. The next
  // paragraph begins at the margin.
  BlockStyle item;
  item.has = bn::epub::kBlockMarker;
  item.marker = std::to_underlying(bn::epub::StyleMarker::kDecimal);
  item.markerNumber = 12;
  for (const int margin : {8, 24}) {
    Fixture fixture;
    fixture.margin = static_cast<std::uint16_t>(margin);
    fixture.Book("book", {{.imported = true, .blocks = {BookParagraph("xxxx xxxx xxxx", item), BookParagraph("xx")}}});
    fixture.Start();
    fixture.Settle();
    std::vector<int> lefts;
    for (const BookViewer::Placed& placed : fixture.viewer->Glyphs()) {
      lefts.push_back(placed.x);
    }
    EXPECT_EQ(lefts,
              (std::vector<int>{0, 10, 20, 38, 53, 68, 83, 106, 121, 136, 151, 38, 53, 68, 83, margin, margin + 15}))
        << margin;
    EXPECT_EQ(fixture.LeftsAt(TopOfLine(1, margin)), (std::vector<int>{38, 53, 68, 83})) << margin;
    EXPECT_EQ(fixture.LeftsAt(TopOfLine(2, margin)), (std::vector<int>{margin, margin + 15})) << margin;
  }
}

TEST(BookViewer, SetsAMarkerInTheItemsOwnFaceWhicheverFaceItsTextBeginsIn) {
  Fixture fixture;
  BookBlock item;
  item.style = ItemStyle(bn::epub::StyleMarker::kLowerAlpha, 1);
  item.pieces = {BookStyle(RunOf(bn::epub::kTextItalic)), BookText("xx")};
  fixture.Book("book", {{.imported = true, .blocks = {item}}});
  fixture.Start();
  fixture.Settle();
  const std::span<const BookViewer::Placed> glyphs = fixture.viewer->Glyphs();
  ASSERT_EQ(glyphs.size(), 4U);
  // "a." in the regular face, and the line's letters in the italic.
  EXPECT_EQ(glyphs[0].width, WidthIn(kRegular, 30));
  EXPECT_EQ(glyphs[2].width, WidthIn(bn::draw::kItalic, 30));
}

TEST(BookViewer, DrawsADiscCircleOrSquareMarkerTheFaceLacksAsAPictureOfItsOwn) {
  for (const bn::epub::StyleMarker marker :
       {bn::epub::StyleMarker::kDisc, bn::epub::StyleMarker::kCircle, bn::epub::StyleMarker::kSquare}) {
    Fixture fixture;
    fixture.Book("book", {{.imported = true, .blocks = {BookParagraph("xx", ItemStyle(marker, 1))}}});
    fixture.Start();
    fixture.Settle();
    const BookViewer::Placed* own = OwnPicture(*fixture.viewer);
    ASSERT_NE(own, nullptr);
    // The test faces' x-height is 10: a disc 6 across with 2 pixels on
    // either side, its top 8 above the baseline, going on 10; the square 5
    // across, the pixel left over at its right and bottom.
    const int across = marker == bn::epub::StyleMarker::kSquare ? 5 : 6;
    EXPECT_EQ(own->width, across);
    EXPECT_EQ(own->height, across);
    EXPECT_EQ(own->x, kMargin + kItemMargin - 8 - 10 + 2);
    EXPECT_EQ(own->y, kMargin + 26 - 8);
    // And the line's two letters beside it.
    EXPECT_EQ(fixture.viewer->Glyphs().size(), 3U);
  }
}

// A rule that the book shows as a line or as space. If `centred` is not 0, the
// book centers the rule and makes it `centred` percent wide.
BookBlock Rule(bool line, std::int16_t centred = 0) {
  BookBlock rule;
  rule.kind = bn::epub::SegmentBlockKind::kRule;
  rule.style.has = bn::epub::kBlockBreaking;
  rule.style.breaking = line ? bn::epub::kBreakRuleLine : std::uint16_t{0};
  if (centred != 0) {
    rule.style.has = static_cast<std::uint16_t>(rule.style.has | bn::epub::kBlockWidth);
    rule.style.breaking = static_cast<std::uint16_t>(rule.style.breaking | bn::epub::kBreakCentred);
    rule.style.width.percent = static_cast<std::int16_t>(centred * 64);
  }
  return rule;
}

// The pictures of a page that are the viewer's own.
std::vector<BookViewer::Placed> OwnPictures(const BookViewer& viewer) {
  std::vector<BookViewer::Placed> own;
  for (const BookViewer::Placed& placed : viewer.Glyphs()) {
    if (placed.own) {
      own.push_back(placed);
    }
  }
  return own;
}

TEST(BookViewer, DrawsARulesLineAQuarterOfTheTextWideAcrossTheMiddleOfItsLine) {
  Fixture fixture;
  fixture.Book("book", {{.imported = true, .blocks = {Rule(true), BookParagraph("x")}}});
  fixture.Start();
  fixture.Settle();
  const std::vector<BookViewer::Placed> own = OwnPictures(*fixture.viewer);
  ASSERT_EQ(own.size(), 1U);
  // How high the rule's line is: the paragraph after it begins where the rule
  // ends, with its baseline 26 pixels down.
  const BookViewer::Placed* letter = nullptr;
  for (const BookViewer::Placed& placed : fixture.viewer->Glyphs()) {
    letter = placed.own ? letter : &placed;
  }
  ASSERT_NE(letter, nullptr);
  const int height = letter->y + letter->height - kMargin - 26;
  // A quarter of the page's 192, centered, and two pixels thick at 30, in the
  // middle of the line.
  EXPECT_EQ(own[0].width, 48);
  EXPECT_EQ(own[0].x, kMargin + 72);
  EXPECT_EQ(own[0].height, 2);
  EXPECT_EQ(own[0].y, kMargin + ((height - 2) / 2));
  // On the panel, all of it is black, and nothing on either side is.
  const auto black = [&fixture](int x, int y) {
    const std::size_t rowBytes = fixture.display.size.RowBytes();
    return (fixture.display.shown[(static_cast<std::size_t>(y) * rowBytes) + (static_cast<std::size_t>(x) / 8)] &
            (0x80U >> (static_cast<unsigned>(x) % 8))) == 0;
  };
  for (int y = own[0].y; y < own[0].y + 2; ++y) {
    EXPECT_FALSE(black(own[0].x - 1, y)) << y;
    for (int x = own[0].x; x < own[0].x + 48; ++x) {
      EXPECT_TRUE(black(x, y)) << x << "," << y;
    }
    EXPECT_FALSE(black(own[0].x + 48, y)) << y;
  }
}

TEST(BookViewer, KeepsARulesLineWhenItDrawsAnotherPictureOfItsOwnAfterIt) {
  Fixture fixture;
  fixture.Book("book", {{.imported = true,
                         .blocks = {Rule(true), BookParagraph("xx", ItemStyle(bn::epub::StyleMarker::kCircle, 1))}}});
  fixture.Start();
  fixture.Settle();
  const std::vector<BookViewer::Placed> own = OwnPictures(*fixture.viewer);
  // The rule's line, and then the circle, each in its own bytes.
  ASSERT_EQ(own.size(), 2U);
  EXPECT_NE(own[0].picture, own[1].picture);
  const std::size_t rowBytes = fixture.display.size.RowBytes();
  for (int y = own[0].y; y < own[0].y + own[0].height; ++y) {
    for (int x = own[0].x; x < own[0].x + own[0].width; ++x) {
      EXPECT_EQ(fixture.display.shown[(static_cast<std::size_t>(y) * rowBytes) + (static_cast<std::size_t>(x) / 8)] &
                    (0x80U >> (static_cast<unsigned>(x) % 8)),
                0U)
          << x << "," << y;
    }
  }
}

TEST(BookViewer, DrawsNoLineForARuleTheBookShowsAsSpace) {
  Fixture fixture;
  fixture.Book("book", {{.imported = true, .blocks = {Rule(false), BookParagraph("x")}}});
  fixture.Start();
  fixture.Settle();
  EXPECT_TRUE(OwnPictures(*fixture.viewer).empty());
  EXPECT_EQ(fixture.viewer->Glyphs().size(), 1U);
}

TEST(BookViewer, DrawsALineWiderThanAPictureMayBeInPiecesSideBySide) {
  Fixture fixture;
  // A page of 752 for the text, and a rule the book centers at full width.
  fixture.display.Resize({.width = 800, .height = 1200});
  fixture.Book("book", {{.imported = true, .blocks = {Rule(true, 100)}}});
  fixture.Start();
  fixture.Settle();
  const std::vector<BookViewer::Placed> own = OwnPictures(*fixture.viewer);
  // A picture is at most 255 wide, so the line needs three. The last one ends
  // where the line ends and overlaps the one before. All three are in one row.
  ASSERT_EQ(own.size(), 3U);
  EXPECT_EQ(own[0].x, kMargin);
  EXPECT_EQ(own[1].x, kMargin + 255);
  EXPECT_EQ(own[2].x, kMargin + 752 - 255);
  for (const BookViewer::Placed& piece : own) {
    EXPECT_EQ(piece.width, 255);
    EXPECT_EQ(piece.y, own[0].y);
    EXPECT_EQ(piece.picture, own[0].picture);
  }
}

TEST(BookViewer, DrawsARulesLineInARowOfATableInItsCell) {
  // Where a rule's line is when it is alone on the page.
  Fixture alone;
  alone.Book("book", {{.imported = true, .blocks = {Rule(true)}}});
  alone.Start();
  alone.Settle();
  const std::vector<BookViewer::Placed> lone = OwnPictures(*alone.viewer);
  ASSERT_EQ(lone.size(), 1U);
  // Two columns of 88 pixels, the second 103 in. The line is a quarter of the
  // second column wide, in its middle, and as far down as when it is alone.
  Fixture fixture;
  BookBlock rule = Rule(true);
  rule.style = InCell(0, 1, rule.style);
  fixture.Book("book", {{.imported = true, .blocks = {BookParagraph("xx", InCell(0, 0)), rule}}});
  fixture.Start();
  fixture.Settle();
  EXPECT_EQ(fixture.LeftsAt(TopOfLine(0)), (std::vector<int>{24, 39}));
  const std::vector<BookViewer::Placed> own = OwnPictures(*fixture.viewer);
  ASSERT_EQ(own.size(), 1U);
  EXPECT_EQ(own[0].width, 22);
  EXPECT_EQ(own[0].x, kMargin + 103 + 33);
  EXPECT_EQ(own[0].height, 2);
  EXPECT_EQ(own[0].y, lone[0].y);
}

// ---- Lines under and through text ----

// Whether the panel shows ink at every pixel of the box from `left` to `right`
// and from `top` to `bottom`, excluding `right` and `bottom`.
bool AllInk(const Fixture& fixture, int left, int right, int top, int bottom) {
  for (int y = top; y < bottom; ++y) {
    for (int x = left; x < right; ++x) {
      if (fixture.display.LevelAt(static_cast<std::size_t>(x), static_cast<std::size_t>(y)) != 0) {
        return false;
      }
    }
  }
  return true;
}

TEST(BookViewer, DrawsALineUnderTheTextTheBookUnderlinesFromItsFirstGlyphToTheEndOfItsLast) {
  Fixture fixture;
  BookBlock block;
  block.pieces = {BookText("x "), BookStyle(RunOf(bn::epub::kTextUnderline)), BookText("xx xx"), BookStyle(RunOf(0)),
                  BookText(" x")};
  fixture.Book("book", {{.imported = true, .blocks = {block}}});
  fixture.Start();
  fixture.Settle();
  // Letters are 15 apart and spaces 8, so the underlined text runs from 47 to
  // 115, its space included. The fonts image specifies nothing about its faces'
  // lines, so at 30 an underline is 3 pixels below the baseline, which is 26
  // down, and 2 thick.
  EXPECT_EQ(fixture.LeftsAt(TopOfLine(0)), (std::vector<int>{24, 47, 62, 85, 100, 123}));
  const std::vector<BookViewer::Placed> own = OwnPictures(*fixture.viewer);
  ASSERT_EQ(own.size(), 1U);
  EXPECT_EQ(own[0].x, 47);
  EXPECT_EQ(own[0].width, 68);
  EXPECT_EQ(own[0].y, kMargin + 26 + 3);
  EXPECT_EQ(own[0].height, 2);
  EXPECT_TRUE(AllInk(fixture, 47, 115, kMargin + 29, kMargin + 31));
  EXPECT_FALSE(AllInk(fixture, 46, 47, kMargin + 29, kMargin + 31));
  EXPECT_FALSE(AllInk(fixture, 115, 116, kMargin + 29, kMargin + 31));
}

TEST(BookViewer, EndsAnUnderlineAtItsLastGlyphAndNotASpaceAfterIt) {
  Fixture fixture;
  BookBlock block;
  block.pieces = {BookStyle(RunOf(bn::epub::kTextUnderline)), BookText("xx  "), BookStyle(RunOf(0)), BookText("x")};
  fixture.Book("book", {{.imported = true, .blocks = {block}}});
  fixture.Start();
  fixture.Settle();
  const std::vector<BookViewer::Placed> own = OwnPictures(*fixture.viewer);
  ASSERT_EQ(own.size(), 1U);
  EXPECT_EQ(own[0].x, kMargin);
  EXPECT_EQ(own[0].width, 30);
}

TEST(BookViewer, BeginsAnUnderlineAtItsFirstGlyphAndNotASpaceBeforeIt) {
  Fixture fixture;
  BookBlock block;
  block.pieces = {BookText("x"), BookStyle(RunOf(bn::epub::kTextUnderline)), BookText(" xx")};
  fixture.Book("book", {{.imported = true, .blocks = {block}}});
  fixture.Start();
  fixture.Settle();
  const std::vector<BookViewer::Placed> own = OwnPictures(*fixture.viewer);
  ASSERT_EQ(own.size(), 1U);
  EXPECT_EQ(own[0].x, kMargin + 23);
  EXPECT_EQ(own[0].width, 30);
}

TEST(BookViewer, UnderlinesNothingOfABlockAfterOneThatEndsUnderlined) {
  Fixture fixture;
  BookBlock block;
  block.pieces = {BookText("x "), BookStyle(RunOf(bn::epub::kTextUnderline)), BookText("xx")};
  fixture.Book("book", {{.imported = true, .blocks = {block, BookParagraph("xx")}}});
  fixture.Start();
  fixture.Settle();
  const std::vector<BookViewer::Placed> own = OwnPictures(*fixture.viewer);
  ASSERT_EQ(own.size(), 1U);
  EXPECT_EQ(own[0].y, kMargin + 29);
}

TEST(BookViewer, InksEveryPixelOfALineDrawnInPiecesAsWideAsAPictureMayBe) {
  Fixture fixture;
  // A page of 752 for the text, and a rule that the book centers as wide as the
  // text and a CSS pixel thick, which is 2 pixels at 30. The viewer draws it in
  // pieces of 255 by 2.
  fixture.display.Resize({.width = 800, .height = 1200});
  fixture.Book("book", {{.imported = true, .blocks = {Rule(true, 100)}}});
  fixture.Start();
  fixture.Settle();
  const std::vector<BookViewer::Placed> own = OwnPictures(*fixture.viewer);
  ASSERT_EQ(own.size(), 3U);
  ASSERT_EQ(own[0].height, 2);
  EXPECT_TRUE(AllInk(fixture, kMargin, kMargin + 752, own[0].y, own[0].y + 2));
}

TEST(BookViewer, DrawsALineThroughStruckTextAndOneUnderItTooIfItIsUnderlined) {
  Fixture fixture;
  BookBlock block;
  block.pieces = {BookStyle(RunOf(bn::epub::kTextLineThrough)), BookText("xx "),
                  BookStyle(RunOf(bn::epub::kTextLineThrough | bn::epub::kTextUnderline)), BookText("xx")};
  fixture.Book("book", {{.imported = true, .blocks = {block}}});
  fixture.Start();
  fixture.Settle();
  // A line through the whole stretch at three fifths of the x-height of 10, and
  // a line under the second word alone.
  std::vector<BookViewer::Placed> own = OwnPictures(*fixture.viewer);
  ASSERT_EQ(own.size(), 2U);
  std::sort(own.begin(), own.end(), [](const auto& a, const auto& b) { return a.y < b.y; });
  EXPECT_EQ(own[0].x, kMargin);
  EXPECT_EQ(own[0].width, 68);
  EXPECT_EQ(own[0].y, kMargin + 26 - 6);
  EXPECT_EQ(own[0].height, 2);
  EXPECT_EQ(own[1].x, kMargin + 38);
  EXPECT_EQ(own[1].width, 30);
  EXPECT_EQ(own[1].y, kMargin + 26 + 3);
}

TEST(BookViewer, DrawsOneLineUnderUnderlinedTextOfTwoFaces) {
  Fixture fixture;
  BookBlock block;
  block.pieces = {BookStyle(RunOf(bn::epub::kTextUnderline)), BookText("x "),
                  BookStyle(RunOf(bn::epub::kTextUnderline | bn::epub::kTextBold)), BookText("x")};
  fixture.Book("book", {{.imported = true, .blocks = {block}}});
  fixture.Start();
  fixture.Settle();
  const std::vector<BookViewer::Placed> own = OwnPictures(*fixture.viewer);
  ASSERT_EQ(own.size(), 1U);
  EXPECT_EQ(own[0].x, kMargin);
  EXPECT_EQ(own[0].width, 38);
}

TEST(BookViewer, DrawsASeparateUnderlineUnderEachLineOfUnderlinedText) {
  Fixture fixture;
  BookBlock block;
  block.style = Aligned(bn::epub::StyleAlign::kJustify);
  block.pieces = {BookStyle(RunOf(bn::epub::kTextUnderline)), BookText("xx xx xx xx xx xx xx")};
  fixture.Book("book", {{.imported = true, .blocks = {block}}});
  fixture.justification = bn::layout::Justification::kAsTheBook;
  fixture.Start();
  fixture.Settle();
  // Five words on the first line, spread to its width of 192, and two on
  // the second.
  const std::vector<BookViewer::Placed> own = OwnPictures(*fixture.viewer);
  ASSERT_EQ(own.size(), 2U);
  EXPECT_EQ(own[0].x, kMargin);
  EXPECT_EQ(own[0].width, 192);
  EXPECT_EQ(own[0].y, kMargin + 29);
  EXPECT_EQ(own[1].x, kMargin);
  EXPECT_EQ(own[1].width, 68);
  EXPECT_EQ(own[1].y, kMargin + 36 + 29);
  EXPECT_EQ(own[1].picture, own[0].picture);
}

TEST(BookViewer, RaisesTheLineUnderRaisedTextWithIt) {
  Fixture fixture;
  BookBlock block;
  block.pieces = {BookStyle(RunOf(bn::epub::kTextUnderline | bn::epub::kTextRaised)), BookText("xx")};
  fixture.Book("book", {{.imported = true, .blocks = {block}}});
  fixture.Start();
  fixture.Settle();
  // Raised a third of the step and a pixel: 11.
  const std::vector<BookViewer::Placed> own = OwnPictures(*fixture.viewer);
  ASSERT_EQ(own.size(), 1U);
  EXPECT_EQ(own[0].y, kMargin + 26 - 11 + 3);
}

TEST(BookViewer, DrawsTheLinesOfRulesAndOfTextFromOneStripOfInk) {
  Fixture fixture;
  BookBlock block;
  block.pieces = {BookStyle(RunOf(bn::epub::kTextUnderline)), BookText("xx")};
  fixture.Book("book", {{.imported = true, .blocks = {Rule(true), block}}});
  fixture.Start();
  fixture.Settle();
  // The rule's line and the underline, each 2 pixels thick.
  const std::vector<BookViewer::Placed> own = OwnPictures(*fixture.viewer);
  ASSERT_EQ(own.size(), 2U);
  EXPECT_EQ(own[0].height, 2);
  EXPECT_EQ(own[1].height, 2);
  EXPECT_EQ(own[1].picture, own[0].picture);
}

TEST(BookViewer, PlacesNoMarkerWhereAnItemsFirstLineIsNotOnThePage) {
  // An item long enough for two pages, and the same paragraph as a plain
  // paragraph. They differ by the marker on the first page, and not at all on
  // the second.
  std::string text;
  for (int word = 0; word < 40; ++word) {
    text += "xxxx ";
  }
  text.pop_back();
  BlockStyle plain = ItemStyle(bn::epub::StyleMarker::kDecimal, 1);
  plain.has = bn::epub::kBlockMarginLeft;
  std::array<std::size_t, 2> first{};
  std::array<std::size_t, 2> second{};
  for (const bool item : {false, true}) {
    Fixture fixture;
    fixture.Book("book",
                 {{.imported = true,
                   .blocks = {BookParagraph(text, item ? ItemStyle(bn::epub::StyleMarker::kDecimal, 1) : plain)}}});
    fixture.Start();
    fixture.Settle();
    first.at(item ? 1 : 0) = fixture.viewer->Glyphs().size();
    fixture.Go(Button::kDown);
    ASSERT_NE(fixture.Where(), "chapter 1 at 0+0");
    second.at(item ? 1 : 0) = fixture.viewer->Glyphs().size();
  }
  EXPECT_EQ(first[1], first[0] + 2);
  EXPECT_EQ(second[1], second[0]);
}

TEST(BookViewer, DrawsAPageThatBeginsPartOfTheWayDownABlockFromTheLineItBeginsWith) {
  Fixture fixture;
  // Thirty words, two to a line, so the first page holds nine lines. The word
  // that begins the second page has taller letters.
  std::string text;
  for (int word = 0; word < 30; ++word) {
    text += word == 18 ? "yyyy " : "xxxx ";
  }
  text.pop_back();
  // The test passes the text to the bundle a few bytes at a time, so that a
  // line's text spans several of the bundle's items.
  fixture.Book("book", {{.imported = true, .blocks = {BookParagraph(text)}}}, 7);
  fixture.Start();
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->Lines().size(), 9U);
  EXPECT_EQ(fixture.viewer->Glyphs().size(), 72U);
  EXPECT_EQ(fixture.viewer->Next(), (ChapterPlace{.block = 0, .into = 90}));

  fixture.Go(Button::kDown);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+90");
  const std::span<const BookViewer::Placed> glyphs = fixture.viewer->Glyphs();
  ASSERT_EQ(glyphs.size(), 48U);
  for (std::size_t i = 0; i < glyphs.size(); ++i) {
    EXPECT_EQ(glyphs[i].height, HeightIn(kSerif, 30) + (i < 4 ? 3 : 0)) << i;
  }
  EXPECT_EQ(glyphs[0].x, 24);
  EXPECT_EQ(glyphs[0].y + glyphs[0].height, kMargin + 26);
  // No line on this page is the block's first line, so none is spread and none
  // is indented.
  EXPECT_EQ(glyphs[47].x, 24 + 60 + 8 + 45);
}

TEST(BookViewer, DrawsABlockBeyondTheChaptersIndexByReadingOnFromTheLastIndexedBlock) {
  Fixture fixture;
  // A chapter with twenty blocks more than its index holds, the last nine with
  // taller letters, and a chapter after it from which to come back.
  BookChapter chapter = Short(65536 + 20);
  for (std::size_t i = chapter.blocks.size() - 9; i < chapter.blocks.size(); ++i) {
    chapter.blocks[i] = BookParagraph("yy");
  }
  fixture.Book("book", {chapter, Short(1)});
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kRight);
  ASSERT_EQ(fixture.Where(), "chapter 2 at 0+0");
  // The last page of the first chapter: its last nine blocks.
  fixture.Go(Button::kUp);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 65547+0");
  const std::span<const BookViewer::Placed> glyphs = fixture.viewer->Glyphs();
  ASSERT_EQ(glyphs.size(), 18U);
  for (const BookViewer::Placed& placed : glyphs) {
    EXPECT_EQ(placed.height, HeightIn(kSerif, 30) + 3);
  }
  // And the page above it, which spans the last block that the index holds.
  fixture.Go(Button::kUp);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 65538+0");
  EXPECT_EQ(fixture.viewer->Glyphs().size(), 18U);
  EXPECT_EQ(fixture.viewer->Glyphs()[0].height, HeightIn(kSerif, 30));
  fixture.Go(Button::kUp);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 65529+0");
  EXPECT_EQ(fixture.viewer->Glyphs().size(), 18U);
  EXPECT_FALSE(fixture.Said("could not")) << fixture.AllLines();
}

TEST(BookViewer, DrawsTheMenuInTheTypefaceTheReaderChoseWhateverTheBooksBodyIsIn) {
  for (const bn::epub::CssFamilyClass body : {bn::epub::CssFamilyClass::kSerif, bn::epub::CssFamilyClass::kSans}) {
    Fixture fixture;
    BookBlock block;
    block.pieces = {BookStyle(RunOf(0, body)), BookText("xx xx xx xx")};
    fixture.Book("book", {{.imported = true, .blocks = {block, block}}});
    fixture.Start();
    fixture.Settle();
    // Every letter on the panel in `role`, a y being three pixels taller than
    // the others. The test faces have no capitals, so each of the menu's
    // capitals is a face's missing glyph, 12 pixels tall in every face, which
    // this leaves out.
    const auto lettersIn = [&fixture](std::uint8_t role) {
      const int height = HeightIn(role, 30);
      std::size_t found = 0;
      for (const BookViewer::Placed& glyph : fixture.viewer->Glyphs()) {
        found += !glyph.own && (glyph.height == height || glyph.height == height + 3) ? 1U : 0U;
      }
      return found;
    };
    for (const bool sans : {false, true}) {
      ASSERT_TRUE(fixture.Choose({"Font", "Typeface", sans ? "Sans" : "Serif"}));
      const std::uint8_t chosen = sans ? kSans : kSerif;
      const std::uint8_t other = sans ? kSerif : kSans;
      // The page's text, which is in the book's body class, is in the typeface
      // chosen, and so are the Size list and its sample.
      EXPECT_GT(lettersIn(chosen), 0U);
      EXPECT_EQ(lettersIn(other), 0U);
      ASSERT_TRUE(fixture.Choose({"Font", "Size"}, true));
      EXPECT_GT(lettersIn(chosen), 0U) << fixture.AllLines();
      EXPECT_EQ(lettersIn(other), 0U) << fixture.AllLines();
      while (fixture.viewer->MenuOpen()) {
        fixture.Go(Button::kBack);
      }
    }
  }
}

}  // namespace
