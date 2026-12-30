#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "bundle_builder.h"
#include "draw/font.h"
#include "draw/letter.h"
#include "epub/package.h"
#include "epub/segment.h"
#include "epub/style_values.h"
#include "font_image.h"
#include "jpeg_builder.h"
#include "outline_image.h"
#include "picture_books.h"
#include "reader/book_viewer.h"
#include "storage_fakes.h"
#include "viewer_fixture.h"

// The pictures on the book viewer's pages, and drop caps.

namespace {

using bn::core::Button;
using bn::epub::BlockStyle;
using bn::epub::RunStyle;
using bn::reader::BookViewer;
using bn::test::BookBlock;
using bn::test::BookChapter;
using bn::test::BookParagraph;
using bn::test::BookPicture;
using bn::test::BookPictureBlock;
using bn::test::BookStyle;
using bn::test::BookText;
using bn::test::PictureFile;
using bn::test::viewer::Aligned;
using bn::test::viewer::Ems;
using bn::test::viewer::Fixture;
using bn::test::viewer::InCell;
using bn::test::viewer::kMargin;
using bn::test::viewer::kMostIndent;
using bn::test::viewer::kRegular;
using bn::test::viewer::kSerif;
using bn::test::viewer::kSpacing;
using bn::test::viewer::LevelsPng;
using bn::test::viewer::OwnPicture;
using bn::test::viewer::PictureTop;
using bn::test::viewer::Short;
using bn::test::viewer::TestFaces;
using bn::test::viewer::TopOfLine;

TEST(BookViewer, DrawsAPictureAmongWordsWhoseSizeIsNotRecordedAsTheMissingGlyphMark) {
  Fixture fixture;
  BookBlock block;
  block.pieces = {BookText("xx"), BookPicture(), BookText("xx")};
  fixture.Book("book", {{.imported = true, .blocks = {block}}});
  fixture.Start();
  fixture.Settle();
  const std::span<const BookViewer::Placed> glyphs = fixture.viewer->Glyphs();
  ASSERT_EQ(glyphs.size(), 5U);
  // The mark is 8 by 12 and advances the pen 10.
  EXPECT_EQ(glyphs[2].width, 8);
  EXPECT_EQ(glyphs[2].height, 12);
  EXPECT_EQ(glyphs[2].x, 24 + 30);
  EXPECT_EQ(glyphs[3].x, 24 + 30 + 10);
}

TEST(BookViewer, DrawsASmallPictureAmongTheWordsInItsLineOnTheBaselineOrFromTheLinesTop) {
  Fixture fixture;
  // Beside text of 30, a picture that a book shows 8 pixels high is 15 high
  // (and 16, 30), so the files are made at those sizes and come out as they
  // are.
  const std::vector<PictureFile> files = {{.name = "OEBPS/a.png", .bytes = LevelsPng(15, 15)},
                                          {.name = "OEBPS/b.png", .bytes = LevelsPng(30, 30)}};
  BookBlock small;
  small.pieces = {BookText("xx"), BookPicture(0, 8, 8), BookText("xx")};
  BookBlock high;
  high.pieces = {BookText("xx"), BookPicture(1, 16, 16), BookText("xx")};
  ASSERT_TRUE(bn::test::PutPictureBook(fixture.storage, "/books/book.epub", Fixture::BundleOf("book"), files,
                                       {{.imported = true, .blocks = {small, high}}}));
  fixture.Start();
  fixture.Settle();
  // Each stands after the two letters of 15, its line's baseline 26 below the
  // line's top. The first stands on the baseline; the second, higher than the
  // line is above its baseline, reaches down from the line's top.
  EXPECT_EQ(PictureTop(fixture, 24 + 30, 15, 15), 24 + 26 - 15) << fixture.AllLines();
  EXPECT_EQ(PictureTop(fixture, 24 + 30, 30, 30), 24 + 36);
  // Each is placed with the glyphs, as one of the page's own pictures, and
  // the letters after it follow it; no mark is drawn.
  const std::span<const BookViewer::Placed> glyphs = fixture.viewer->Glyphs();
  ASSERT_EQ(glyphs.size(), 10U);
  EXPECT_EQ(glyphs[2].kind, BookViewer::Placed::Kind::kOwn);
  EXPECT_EQ(glyphs[2].x, glyphs[1].x + 15);
  EXPECT_EQ(glyphs[2].width, 15);
  EXPECT_EQ(glyphs[3].x, glyphs[1].x + 15 + 15);
  EXPECT_EQ(glyphs[7].kind, BookViewer::Placed::Kind::kOwn);
  EXPECT_EQ(glyphs[7].x, glyphs[6].x + 15);
  EXPECT_EQ(glyphs[7].height, 30);
  EXPECT_EQ(glyphs[8].x, glyphs[6].x + 15 + 30);
  EXPECT_TRUE(fixture.Said("book: 2 pictures on the page, ready in ")) << fixture.AllLines();
}

// Whether the panel shows a test picture `width` by `height` with its top left
// corner at `left` across and `top` down.
bool ShowsPictureAt(const Fixture& fixture, std::int32_t left, std::int32_t top, std::uint32_t width,
                    std::uint32_t height) {
  for (std::uint32_t y = 0; y < height; ++y) {
    for (std::uint32_t x = 0; x < width; ++x) {
      if (fixture.display.LevelAt(static_cast<std::uint32_t>(left) + x, static_cast<std::uint32_t>(top) + y) !=
          bn::test::viewer::PictureLevel(x, y)) {
        return false;
      }
    }
  }
  return true;
}

TEST(BookViewer, DrawsEverySmallPictureAmongTheWordsOfAPageWithMoreThanEight) {
  Fixture fixture;
  // Twelve pictures that differ, then the first again twenty times, each 15 by
  // 15 beside text of 30.
  std::vector<PictureFile> files;
  BookBlock block;
  for (std::uint16_t number = 0; number < 12; ++number) {
    files.push_back({.name = "OEBPS/p" + std::to_string(number) + ".png", .bytes = LevelsPng(15, 15)});
    block.pieces.push_back(BookPicture(number, 8, 8));
    block.pieces.push_back(BookText(" "));
  }
  for (int time = 0; time < 20; ++time) {
    block.pieces.push_back(BookPicture(0, 8, 8));
    block.pieces.push_back(BookText(" "));
  }
  ASSERT_TRUE(bn::test::PutPictureBook(fixture.storage, "/books/book.epub", Fixture::BundleOf("book"), files,
                                       {{.imported = true, .blocks = {block}}}));
  fixture.Start();
  fixture.Settle();
  // Each is one of the page's own pictures, the first made once, and the panel
  // shows every one where it is placed.
  std::size_t placed = 0;
  for (const BookViewer::Placed& glyph : fixture.viewer->Glyphs()) {
    if (glyph.kind == BookViewer::Placed::Kind::kOwn) {
      ++placed;
      EXPECT_TRUE(ShowsPictureAt(fixture, glyph.x, glyph.y, 15, 15)) << glyph.x << "," << glyph.y;
    }
  }
  EXPECT_EQ(placed, 32U);
  EXPECT_EQ(fixture.LinesThatBegin("book: picture ").size(), 12U) << fixture.AllLines();
  EXPECT_TRUE(fixture.Said("book: 12 pictures on the page, ready in ")) << fixture.AllLines();
}

// Whether the panel is white from `left` to `right` across and `top` to
// `bottom` down.
bool WhiteBetween(const Fixture& fixture, std::uint32_t left, std::uint32_t right, std::uint32_t top,
                  std::uint32_t bottom) {
  for (std::uint32_t y = top; y < bottom; ++y) {
    for (std::uint32_t x = left; x < right; ++x) {
      if (fixture.display.LevelAt(x, y) != 3) {
        return false;
      }
    }
  }
  return true;
}

TEST(BookViewer, ReportsProgressiveJpegScanCountsOnTheirOwnLine) {
  Fixture fixture;
  bn::test::JpegPicture picture;
  picture.Make();
  bn::test::JpegOptions options;
  options.frame = 0xC2;
  for (std::uint8_t k = 0; k <= 20; ++k) {
    options.scans.push_back({{0}, k, k, 0, 0});
  }
  options.scans.push_back({{0}, 21, 63, 0, 0});
  const std::vector<PictureFile> files = {
      {.name = "a.jpg", .bytes = bn::test::JpegFile(picture, options), .kind = bn::epub::MediaType::kJpeg}};
  const std::vector<BookChapter> chapters = {{.imported = true, .blocks = {BookPictureBlock(0, 40, 30)}}};
  ASSERT_TRUE(
      bn::test::PutPictureBook(fixture.storage, "/books/book.epub", Fixture::BundleOf("book"), files, chapters));
  fixture.Start();
  fixture.Settle();
  EXPECT_EQ(fixture.LinesThatBegin("book: picture ").size(), 1U);
  const auto scans = fixture.LinesThatBegin("book: JPEG 1, copying ");
  ASSERT_EQ(scans.size(), 1U) << fixture.AllLines();
  EXPECT_TRUE(scans.front().ends_with(" ms, 16 scans, 6 left out")) << scans.front();
}

TEST(BookViewer, DrawsABlockPictureInItsLineAtItsSizeAndAlignedAsTheBlockSpecifies) {
  Fixture fixture;
  const std::vector<PictureFile> files = {{.name = "OEBPS/a.png", .bytes = LevelsPng(40, 30)}};
  const std::vector<BookChapter> chapters = {
      {.imported = true,
       .blocks = {BookParagraph("xx"), BookPictureBlock(0, 40, 30, Aligned(bn::epub::StyleAlign::kCenter)),
                  BookPictureBlock(0, 40, 30, Aligned(bn::epub::StyleAlign::kRight)), BookPictureBlock(0, 40, 30)}}};
  ASSERT_TRUE(
      bn::test::PutPictureBook(fixture.storage, "/books/book.epub", Fixture::BundleOf("book"), files, chapters));
  fixture.Start();
  fixture.Settle();
  // The text is 192 wide from 24 in.
  const int centred = PictureTop(fixture, 24 + ((192 - 40) / 2), 40, 30);
  const int right = PictureTop(fixture, 24 + 192 - 40, 40, 30);
  const int left = PictureTop(fixture, 24, 40, 30);
  // Under the line of text, one under another, each line its picture's height.
  EXPECT_EQ(centred, 24 + 36) << fixture.AllLines();
  EXPECT_EQ(right, centred + 30);
  EXPECT_EQ(left, right + 30);
  // Nothing else beside them.
  EXPECT_TRUE(WhiteBetween(fixture, 0, 100, 60, 90));
  EXPECT_TRUE(WhiteBetween(fixture, 140, 240, 60, 90));
  EXPECT_TRUE(fixture.Said("book: the viewer reads its pictures from /books/book.epub")) << fixture.AllLines();
  // The viewer logs each once: it makes the first and finds the others made.
  const std::vector<std::string> said = fixture.LinesThatBegin("book: picture ");
  ASSERT_EQ(said.size(), 3U) << fixture.AllLines();
  EXPECT_EQ(said[0].rfind("book: picture 1 of 1, 40x30: made from a PNG, gray, read at 40x30 in ", 0), 0U) << said[0];
  EXPECT_EQ(said[1], "book: picture 1 of 1, 40x30: from the cache");
  EXPECT_EQ(said[2], "book: picture 1 of 1, 40x30: from the cache");
  EXPECT_TRUE(fixture.Said("book: 3 pictures on the page, ready in ")) << fixture.AllLines();
  // The menu's only book is this one, which the menu opens again.
  EXPECT_EQ(fixture.CardBooks().size(), 1U);
  ASSERT_TRUE(fixture.Choose({"Books", "book"}));
  EXPECT_EQ(fixture.LinesThatBegin("book: book.epub: ").size(), 2U) << fixture.AllLines();
}

TEST(BookViewer, ScalesAPictureWiderThanThePageToThePageWidthAndShowsItFromTheCacheWhenItsPageReturns) {
  Fixture fixture;
  const std::vector<PictureFile> files = {{.name = "a.png", .bytes = LevelsPng(400, 100)}};
  const std::vector<BookChapter> chapters = {{.imported = true, .blocks = {BookPictureBlock(0, 400, 100)}}, Short(1)};
  ASSERT_TRUE(
      bn::test::PutPictureBook(fixture.storage, "/books/book.epub", Fixture::BundleOf("book"), files, chapters));
  fixture.Start();
  fixture.Settle();
  std::vector<std::string> said = fixture.LinesThatBegin("book: picture ");
  ASSERT_EQ(said.size(), 1U) << fixture.AllLines();
  EXPECT_EQ(said[0].rfind("book: picture 1 of 1, 192x48: made from a PNG, gray, read at 400x100 in ", 0), 0U)
      << said[0];
  // Its box has ink in it, and none is outside it.
  EXPECT_FALSE(WhiteBetween(fixture, 24, 216, 24, 72));
  EXPECT_TRUE(WhiteBetween(fixture, 0, 24, 0, 400));
  EXPECT_TRUE(WhiteBetween(fixture, 216, 240, 0, 400));
  EXPECT_TRUE(WhiteBetween(fixture, 24, 216, 72, 400));
  // Down from the page, and back up to it.
  fixture.Go(Button::kDown);
  fixture.Go(Button::kUp);
  said = fixture.LinesThatBegin("book: picture ");
  ASSERT_EQ(said.size(), 2U) << fixture.AllLines();
  EXPECT_EQ(said[1], "book: picture 1 of 1, 192x48: from the cache");
  EXPECT_FALSE(WhiteBetween(fixture, 24, 216, 24, 72));
}

// Shows a book whose one chapter is a table row of two cells: the words "xx",
// and `cell`, whose picture is `width` by `height` pixels.
void ShowTableRow(Fixture& fixture, std::uint16_t width, std::uint16_t height, BookBlock cell) {
  cell.style = InCell(0, 1, cell.style);
  const std::vector<PictureFile> files = {{.name = "a.png", .bytes = LevelsPng(width, height)}};
  const std::vector<BookChapter> chapters = {{.imported = true, .blocks = {BookParagraph("xx", InCell(0, 0)), cell}}};
  ASSERT_TRUE(
      bn::test::PutPictureBook(fixture.storage, "/books/book.epub", Fixture::BundleOf("book"), files, chapters));
  fixture.Start();
  fixture.Settle();
}

TEST(BookViewer, LaysOutATableRowInOrderWhereAPictureAmongTheWordsIsWiderThanItsCell) {
  // A plate beside its caption: in the second of two columns of 88 pixels, a
  // picture of 400 by 100 would be 88 by 22 on a line of its own. So the
  // viewer lays out the row in order: the caption, and below it the picture
  // across the page, 192 by 48.
  Fixture fixture;
  BookBlock plate;
  plate.pieces = {BookPicture(0, 400, 100), BookText(" ")};
  ShowTableRow(fixture, 400, 100, plate);
  const std::vector<std::string> said = fixture.LinesThatBegin("book: picture ");
  ASSERT_EQ(said.size(), 1U) << fixture.AllLines();
  EXPECT_EQ(said[0].rfind("book: picture 1 of 1, 192x48: made from a PNG", 0), 0U) << said[0];
  EXPECT_EQ(fixture.LeftsAt(TopOfLine(0)), (std::vector<int>{24, 39}));
  // Its box has ink in it, and none is beside the caption or below the box.
  EXPECT_FALSE(WhiteBetween(fixture, 24, 24 + 192, kMargin + 36, kMargin + 36 + 48));
  EXPECT_TRUE(WhiteBetween(fixture, 55, 240, 0, kMargin + 36));
  EXPECT_TRUE(WhiteBetween(fixture, 0, 240, kMargin + 36 + 48, 400));
  EXPECT_EQ(fixture.viewer->Glyphs().size(), 2U);
}

TEST(BookViewer, LaysOutATableRowInOrderWhereABlockPictureIsWiderThanItsCell) {
  Fixture fixture;
  ShowTableRow(fixture, 400, 100, BookPictureBlock(0, 400, 100));
  const std::vector<std::string> said = fixture.LinesThatBegin("book: picture ");
  ASSERT_EQ(said.size(), 1U) << fixture.AllLines();
  EXPECT_EQ(said[0].rfind("book: picture 1 of 1, 192x48: made from a PNG", 0), 0U) << said[0];
  EXPECT_EQ(fixture.LeftsAt(TopOfLine(0)), (std::vector<int>{24, 39}));
  EXPECT_FALSE(WhiteBetween(fixture, 24, 24 + 192, kMargin + 36, kMargin + 36 + 48));
  EXPECT_TRUE(WhiteBetween(fixture, 0, 240, kMargin + 36 + 48, 400));
}

TEST(BookViewer, KeepsATableRowSideBySideWhenTheDrawnWidthRoundsToTheCellWidth) {
  // Both pictures are 88 pixels wide at the page's 352-pixel height.
  // Scaling to 88 first would lose a pixel of height for the shorter one.
  for (const std::uint16_t height : {std::uint16_t{399}, std::uint16_t{400}}) {
    Fixture fixture;
    ShowTableRow(fixture, 100, height, BookPictureBlock(0, 100, height));
    const auto lines = fixture.viewer->Lines();
    ASSERT_EQ(lines.size(), 2U) << height;
    EXPECT_NE(lines[1].room, 0);
    EXPECT_EQ(lines[1].top, lines[0].top);
    EXPECT_TRUE(fixture.Said("book: picture 1 of 1, 88x352:")) << fixture.AllLines();
  }
}

TEST(BookViewer, DrawsAnSvgFileInItsLineAndLogsWhatItLeftOut) {
  Fixture fixture;
  const std::string_view svg =
      "<svg xmlns='http://www.w3.org/2000/svg' width='60' height='40'><rect width='60' height='40'/>"
      "<text x='5' y='20'>Words</text><image width='9' height='9'/></svg>";
  const std::vector<PictureFile> files = {
      {.name = "a.svg", .bytes = {svg.begin(), svg.end()}, .kind = bn::epub::MediaType::kSvg}};
  const std::vector<BookChapter> chapters = {{.imported = true, .blocks = {BookPictureBlock(0, 60, 40)}}};
  ASSERT_TRUE(
      bn::test::PutPictureBook(fixture.storage, "/books/book.epub", Fixture::BundleOf("book"), files, chapters));
  fixture.Start();
  fixture.Settle();
  const std::vector<std::string> said = fixture.LinesThatBegin("book: picture ");
  ASSERT_EQ(said.size(), 1U) << fixture.AllLines();
  EXPECT_EQ(said[0].rfind("book: picture 1 of 1, 60x40: made from an SVG, ok, in ", 0), 0U) << said[0];
  EXPECT_EQ(
      fixture.LinesThatBegin("book: SVG "),
      (std::vector<std::string>{"book: SVG 1, 1 shape, 0 strokes; left out, or not drawn as written: text, a picture"}))
      << fixture.AllLines();
  EXPECT_FALSE(WhiteBetween(fixture, kMargin, kMargin + 60, kMargin, kMargin + 40));
}

TEST(BookViewer, ContinuesALongListOfOmissionsWithoutCuttingAName) {
  Fixture fixture;
  const std::string_view svg =
      "<svg xmlns='http://www.w3.org/2000/svg' width='60' height='40'>"
      "<rect width='60' height='40' fill='url(#paint)' filter='url(#filter)' mask='url(#mask)' clip-path='url(#clip)'/>"
      "<text>Words</text><image width='9' height='9'/><use href='#missing'/><foreignObject/><animate/><unknown/></svg>";
  const std::vector<PictureFile> files = {
      {.name = "a.svg", .bytes = {svg.begin(), svg.end()}, .kind = bn::epub::MediaType::kSvg}};
  const std::vector<BookChapter> chapters = {{.imported = true, .blocks = {BookPictureBlock(0, 60, 40)}}};
  ASSERT_TRUE(
      bn::test::PutPictureBook(fixture.storage, "/books/book.epub", Fixture::BundleOf("book"), files, chapters));
  fixture.Start();
  fixture.Settle();
  EXPECT_EQ(fixture.LinesThatBegin("book: SVG "),
            (std::vector<std::string>{
                "book: SVG 1, 0 shapes, 0 strokes; left out, or not drawn as written: text, a picture, a use of an "
                "undefined element, a paint other than an earlier linear gradient, a clip path, a mask",
                "book: SVG 1, continued: a filter, a foreign object, animation or a script, an unknown element"}))
      << fixture.AllLines();
}

TEST(BookViewer, StacksATableRowForAWidePictureEvenWhenItIsOnlyOnePixelHigh) {
  Fixture fixture;
  ShowTableRow(fixture, 180, 1, BookPictureBlock(0, 180, 1));
  const auto lines = fixture.viewer->Lines();
  ASSERT_EQ(lines.size(), 2U);
  EXPECT_EQ(lines[1].room, 0);
  EXPECT_GT(lines[1].top, lines[0].top);
  EXPECT_TRUE(fixture.Said("book: picture 1 of 1, 180x1:")) << fixture.AllLines();
}

TEST(BookViewer, DrawsAPictureThatFitsItsTableCellAtItsOwnSizeBesideTheRowsOtherCell) {
  // Two columns of 88 pixels, the second 103 in. A picture of 60 by 40 fits
  // the second, and the viewer draws it there at its own size, at the top of
  // the row, whether it is a block or among the words on a line of its own.
  for (const bool among : {false, true}) {
    Fixture fixture;
    BookBlock cell = BookPictureBlock(0, 60, 40);
    if (among) {
      cell = BookBlock{};
      cell.pieces = {BookPicture(0, 60, 40), BookText(" ")};
    }
    ShowTableRow(fixture, 60, 40, cell);
    const std::vector<std::string> said = fixture.LinesThatBegin("book: picture ");
    ASSERT_EQ(said.size(), 1U) << fixture.AllLines();
    EXPECT_EQ(said[0].rfind("book: picture 1 of 1, 60x40: made from a PNG", 0), 0U) << said[0];
    EXPECT_EQ(fixture.LeftsAt(TopOfLine(0)), (std::vector<int>{24, 39})) << among;
    EXPECT_EQ(PictureTop(fixture, 24 + 103, 60, 40), kMargin) << among;
    EXPECT_TRUE(WhiteBetween(fixture, 0, 240, kMargin + 40, 400)) << among;
  }
}

TEST(BookViewer, DrawsASmallPictureAmongTheWordsOfATableCellNoWiderThanTheCell) {
  // In the second of two columns of 88 pixels, 103 in, a picture that a book
  // shows 150 by 10 would be 285 by 19 beside text of 30. The viewer keeps
  // the row side by side and draws the picture 88 by 6, as wide as the cell,
  // on the baseline of the cell's line.
  Fixture fixture;
  BookBlock cell;
  cell.pieces = {BookPicture(0, 150, 10)};
  ShowTableRow(fixture, 88, 6, cell);
  const std::vector<std::string> said = fixture.LinesThatBegin("book: picture ");
  ASSERT_EQ(said.size(), 1U) << fixture.AllLines();
  EXPECT_EQ(said[0].rfind("book: picture 1 of 1, 88x6 among the words: made from a PNG in ", 0), 0U) << said[0];
  EXPECT_EQ(PictureTop(fixture, 24 + 103, 88, 6), kMargin + 26 - 6);
  const auto lines = fixture.viewer->Lines();
  ASSERT_EQ(lines.size(), 2U);
  EXPECT_NE(lines[1].room, 0);
  EXPECT_EQ(lines[1].top, lines[0].top);
}

TEST(BookViewer, ShowsThePageWithoutAPictureWhoseEpubItCannotFind) {
  Fixture fixture;
  const std::vector<PictureFile> files = {{.name = "a.png", .bytes = LevelsPng(40, 30)}};
  const std::vector<BookChapter> chapters = {
      {.imported = true, .blocks = {BookPictureBlock(0, 40, 30), BookParagraph("xx")}}};
  ASSERT_TRUE(
      bn::test::PutPictureBook(fixture.storage, "/books/book.epub", Fixture::BundleOf("book"), files, chapters));
  // The EPUB is removed once the viewer has listed the books, so the viewer
  // opens the bundle as it is.
  fixture.Start();
  ASSERT_EQ(fixture.storage.Remove("/books/book.epub"), bn::core::StorageStatus::kOk);
  fixture.Settle();
  const std::vector<std::string> said = fixture.LinesThatBegin("book: picture ");
  ASSERT_EQ(said.size(), 1U) << fixture.AllLines();
  EXPECT_EQ(said[0], "book: picture 1 of 1, 40x30: not shown, the viewer did not find its EPUB");
  EXPECT_TRUE(WhiteBetween(fixture, 24, 64, 24, 54));
  // The viewer shows the text after it, under where the picture would be.
  ASSERT_EQ(fixture.PagesSaid().size(), 1U);
  EXPECT_EQ(fixture.LeftsAt(24 + 30 + 26 - 15).size(), 2U) << fixture.AllLines();
}

TEST(BookViewer, AbandonsMakingAPagesPicturesForAPressAndMakesThemWhenThePageReturns) {
  Fixture fixture;
  const std::vector<PictureFile> files = {{.name = "a.png", .bytes = LevelsPng(40, 30)}};
  const std::vector<BookChapter> chapters = {{.imported = true, .blocks = {BookPictureBlock(0, 40, 30)}}, Short(1)};
  ASSERT_TRUE(
      bn::test::PutPictureBook(fixture.storage, "/books/book.epub", Fixture::BundleOf("book"), files, chapters));
  fixture.Start();
  // Down before the first page has been shown: the viewer abandons that page
  // for the next one.
  fixture.Press(Button::kDown);
  fixture.Settle();
  EXPECT_EQ(fixture.PagesSaid(), std::vector<std::string>{"chapter 2 at 0+0"}) << fixture.AllLines();
  EXPECT_TRUE(fixture.LinesThatBegin("book: picture ").empty()) << fixture.AllLines();
  // The viewer kept none of the picture and makes it once Up shows its page.
  fixture.Go(Button::kUp);
  const std::vector<std::string> said = fixture.LinesThatBegin("book: picture ");
  ASSERT_EQ(said.size(), 1U) << fixture.AllLines();
  EXPECT_EQ(said[0].rfind("book: picture 1 of 1, 40x30: made from ", 0), 0U) << said[0];
  EXPECT_EQ(PictureTop(fixture, 24, 40, 30), 24);
}

TEST(BookViewer, SkipsAPendingPageWithoutShowingItWhenThePressAfterGoesTheSameWay) {
  Fixture fixture;
  // A page of nine lines, and after it a page that begins with a picture,
  // and another page.
  BookChapter chapter = Short(9);
  chapter.blocks.push_back(BookPictureBlock(0, 40, 30));
  for (int block = 0; block < 16; ++block) {
    chapter.blocks.push_back(BookParagraph("xx"));
  }
  const std::vector<PictureFile> files = {{.name = "a.png", .bytes = LevelsPng(40, 30)}};
  ASSERT_TRUE(
      bn::test::PutPictureBook(fixture.storage, "/books/book.epub", Fixture::BundleOf("book"), files, {chapter}));
  fixture.Start();
  fixture.Settle();
  ASSERT_EQ(fixture.Where(), "chapter 1 at 0+0");
  // Down, and Down again while the viewer looks for that page.
  fixture.clock.step = 30000;
  fixture.Press(Button::kDown);
  fixture.viewer->Tick();
  fixture.Press(Button::kDown);
  fixture.clock.step = 10;
  fixture.Settle();
  // The viewer laid out the page with the picture, to find where the next page
  // begins, and did not show it, so it did not make its picture.
  ASSERT_EQ(fixture.PagesSaid().size(), 2U) << fixture.AllLines();
  EXPECT_NE(fixture.PagesSaid()[1], "chapter 1 at 9+0");
  EXPECT_TRUE(fixture.LinesThatBegin("book: picture ").empty()) << fixture.AllLines();
  // It is the page above the one shown, and the viewer makes its picture when
  // Up returns to it.
  fixture.Go(Button::kUp);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 9+0");
  EXPECT_EQ(fixture.LinesThatBegin("book: picture ").size(), 1U) << fixture.AllLines();
}

TEST(BookViewer, CountsAPictureWhoseSizeTheChapterDoesNotKnowAsNotPlaced) {
  Fixture fixture;
  BookBlock unknown;
  unknown.kind = bn::epub::SegmentBlockKind::kPicture;
  unknown.pieces.push_back(BookPicture());
  const std::vector<BookChapter> chapters = {{.imported = true, .blocks = {unknown, BookParagraph("After it.")}}};
  ASSERT_TRUE(bn::test::PutPictureBook(fixture.storage, "/books/book.epub", Fixture::BundleOf("book"), {}, chapters));
  fixture.Start();
  fixture.Settle();
  EXPECT_TRUE(fixture.LinesThatBegin("book: picture ").empty()) << fixture.AllLines();
  EXPECT_TRUE(fixture.Said("book: of that page, 1 picture not placed")) << fixture.AllLines();
}

// ---- Drop caps ----

// The test faces, with outlines for the serif in regular: a W, a box 100
// to 600 units across and 700 high, of 1,000 to the em; and a Q, the same
// box with a tail that reaches 400 units below the baseline.
std::vector<std::uint8_t> ImageWithAW() {
  bn::test::ImageOutlines serif;
  serif.role = kSerif;
  serif.style = kRegular;
  serif.glyphs['W'] = {.advance = 700, .bytes = bn::test::OutlineOf({bn::test::BoxContour(100, 0, 600, 700)})};
  serif.glyphs['Q'] = {.advance = 700, .bytes = bn::test::OutlineOf({bn::test::BoxContour(100, -400, 600, 700)})};
  return bn::test::WithOutlines(bn::test::FontImageBytes(TestFaces()), {serif});
}

// A paragraph whose first character, a W three times the size of its text, is a
// drop cap, followed by words of two x. `capital` names another character of
// the image to use in the W's place.
BookBlock DroppingAW(std::size_t words, BlockStyle style = {}, char capital = 'W') {
  style.has = static_cast<std::uint16_t>(style.has | bn::epub::kBlockBreaking);
  style.breaking = static_cast<std::uint16_t>(style.breaking | (1U << bn::epub::kBreakDroppedShift));
  RunStyle large;
  large.size = 3000;
  std::string text;
  for (std::size_t i = 0; i < words; ++i) {
    text += i == 0 ? "xx" : " xx";
  }
  BookBlock block;
  block.style = style;
  block.pieces = {BookStyle(large), BookText(std::string(1, capital)), BookStyle(RunStyle{}), BookText(text)};
  return block;
}

// What the W measures beside two lines of the serif at 30, 36 pixels apart, at
// the size whose capitals are as high as a line plus the text's capitals, 21
// pixels.
struct ExpectedW {
  bn::draw::LetterMeasures measures;
  int width = 0;  // How much narrower the lines beside it are.
};

ExpectedW WBesideTwoLines(const std::vector<std::uint8_t>& image, std::uint32_t capital = 'W') {
  bn::draw::FontImage fonts;
  EXPECT_EQ(fonts.Open(std::span<const std::uint8_t>(image)), bn::draw::FontStatus::kOk);
  const bn::draw::OutlineFace face = fonts.FindOutlines(bn::draw::FaceRole::kSerif, kRegular);
  bn::draw::OutlineGlyph glyph;
  EXPECT_TRUE(face.Find(capital, glyph));
  const bn::draw::Fixed size = bn::draw::LetterPainter::SizeForCapitals(face, (36 * 64) + (21 * 64));
  ExpectedW expected;
  const std::expected<bn::draw::LetterMeasures, bn::draw::LetterStatus> measures =
      bn::draw::LetterPainter::Measure(glyph, face.Units(), size);
  EXPECT_TRUE(measures.has_value());
  expected.measures = measures.value_or(bn::draw::LetterMeasures{});
  // Its ink, plus a third of the size at which the text is laid out.
  expected.width = expected.measures.width + 10;
  return expected;
}

TEST(BookViewer, DrawsADropCapBesideItsLinesAndBeginsThemAfterIt) {
  Fixture fixture;
  fixture.image = ImageWithAW();
  const ExpectedW w = WBesideTwoLines(fixture.image);
  ASSERT_GT(w.measures.width, 0);
  fixture.Book("book", {{.imported = true, .blocks = {DroppingAW(12)}}});
  fixture.Start();
  fixture.Settle();
  ASSERT_EQ(fixture.viewer->Shown(), 1U);

  // Its ink begins at the margin, and it stands on the second line's baseline:
  // 26 pixels down for the first line's, and 36 more.
  const BookViewer::Placed* letter = OwnPicture(*fixture.viewer);
  ASSERT_NE(letter, nullptr);
  EXPECT_EQ(letter->x, kMargin);
  EXPECT_EQ(letter->width, w.measures.width);
  EXPECT_EQ(letter->height, w.measures.height);
  EXPECT_EQ(letter->y, kMargin + 26 + 36 - w.measures.top);
  // The two lines beside it begin after it, the first with the words and
  // not the W, and the third at the margin.
  EXPECT_EQ(fixture.LeftsAt(TopOfLine(0)).front(), kMargin + w.width);
  EXPECT_EQ(fixture.LeftsAt(TopOfLine(1)).front(), kMargin + w.width);
  EXPECT_EQ(fixture.LeftsAt(TopOfLine(2)).front(), kMargin);
  EXPECT_TRUE(fixture.Said("book: a drop cap beside 2 lines, " + std::to_string(w.measures.width) + " pixels across"));
  // And on the panel: full ink in the middle of it.
  EXPECT_EQ(fixture.display.LevelAt(static_cast<std::size_t>(letter->x + (letter->width / 2)),
                                    static_cast<std::size_t>(letter->y + (letter->height / 2))),
            0);
}

TEST(BookViewer, BeginsOneMoreLineAfterADropCapWhoseTailReachesIntoIt) {
  Fixture fixture;
  fixture.image = ImageWithAW();
  // A Q as large as a capital beside two lines, with a tail that reaches
  // into the third line and not into the fourth.
  const ExpectedW q = WBesideTwoLines(fixture.image, 'Q');
  const int tail = q.measures.height - q.measures.top;
  ASSERT_GT(tail, 36 - 26) << "the tail ends above the third line's text";
  ASSERT_LE(tail, 36);
  fixture.Book("book", {{.imported = true, .blocks = {DroppingAW(24, {}, 'Q')}}});
  fixture.Start();
  fixture.Settle();
  ASSERT_EQ(fixture.viewer->Shown(), 1U);

  // The capital stands on the second line's baseline, as a capital with no
  // tail does, and its tail hangs below that baseline.
  const BookViewer::Placed* letter = OwnPicture(*fixture.viewer);
  ASSERT_NE(letter, nullptr);
  EXPECT_EQ(letter->x, kMargin);
  EXPECT_EQ(letter->height, q.measures.height);
  EXPECT_EQ(letter->y, kMargin + 26 + 36 - q.measures.top);
  // Three lines begin after the capital, and the fourth begins at the margin.
  EXPECT_EQ(fixture.LeftsAt(TopOfLine(0)).front(), kMargin + q.width);
  EXPECT_EQ(fixture.LeftsAt(TopOfLine(1)).front(), kMargin + q.width);
  EXPECT_EQ(fixture.LeftsAt(TopOfLine(2)).front(), kMargin + q.width);
  EXPECT_EQ(fixture.LeftsAt(TopOfLine(3)).front(), kMargin);
  // No glyph of the text lies over the capital's picture.
  for (const BookViewer::Placed& placed : fixture.viewer->Glyphs()) {
    if (placed.kind != BookViewer::Placed::Kind::kOwn) {
      EXPECT_FALSE(placed.x < letter->x + letter->width && placed.y < letter->y + letter->height &&
                   placed.y + placed.height > letter->y)
          << placed.x << ", " << placed.y;
    }
  }
  EXPECT_TRUE(fixture.Said("book: a drop cap beside 3 lines, "));
}

TEST(BookViewer, BeginsTheFirstLineBesideADropCapWithoutItsIndent) {
  Fixture fixture;
  fixture.image = ImageWithAW();
  const ExpectedW w = WBesideTwoLines(fixture.image);
  // A first line indented by half the size the text is read at, 15 pixels,
  // which a paragraph with a drop cap does not keep.
  BlockStyle indented;
  indented.has = bn::epub::kBlockIndent;
  indented.indent = Ems(32);
  ASSERT_LE(15, kMostIndent);
  fixture.Book("book", {{.imported = true, .blocks = {DroppingAW(12, indented), BookParagraph("xx", indented)}}});
  fixture.Start();
  fixture.Settle();
  const BookViewer::Placed* letter = OwnPicture(*fixture.viewer);
  ASSERT_NE(letter, nullptr);
  EXPECT_EQ(letter->x, kMargin);
  EXPECT_EQ(fixture.LeftsAt(TopOfLine(0)).front(), kMargin + w.width);
  EXPECT_EQ(fixture.LeftsAt(TopOfLine(1)).front(), kMargin + w.width);
  // The paragraph after, which has no capital, keeps it.
  bool indentedAfter = false;
  for (int line = 2; line < 9; ++line) {
    const std::vector<int> lefts = fixture.LeftsAt(TopOfLine(line));
    if (lefts.size() == 2 && lefts.front() == kMargin + 15) {
      indentedAfter = true;
    }
  }
  EXPECT_TRUE(indentedAfter);
}

TEST(BookViewer, PlacesAnItemsMarkerASpaceOutsideItsDropCapWhateverItsIndent) {
  // An item of a list that begins with a drop cap, 40 of a book's pixels in from
  // the page's text, with its first line indented by 15 pixels, or reaching out
  // by as many, or neither. The capital stands where the item's later lines
  // begin, so "7.", two marks of 10 pixels, ends a space of 8 before that.
  for (const bool fromRight : {false, true}) {
    for (const int ems : {32, -32, 0}) {
      Fixture fixture;
      fixture.image = ImageWithAW();
      BlockStyle item;
      item.has =
          static_cast<std::uint16_t>(std::uint32_t{bn::epub::kBlockMarker} | bn::epub::kBlockMarginLeft |
                                     bn::epub::kBlockMarginRight | bn::epub::kBlockIndent | bn::epub::kBlockDirection);
      item.marginLeft.px = 320;
      item.marginRight.px = 320;
      item.indent = Ems(static_cast<std::int16_t>(ems));
      item.direction = fromRight ? 1 : 0;
      item.marker = std::to_underlying(bn::epub::StyleMarker::kDecimal);
      item.markerNumber = 7;
      fixture.Book("book", {{.imported = true, .blocks = {DroppingAW(12, item)}}});
      fixture.Start();
      fixture.Settle();
      const std::string which = std::to_string(ems) + (fromRight ? " from the right" : " from the left");
      const BookViewer::Placed* letter = OwnPicture(*fixture.viewer);
      ASSERT_NE(letter, nullptr) << which;
      // The marks are the only glyphs outside the capital.
      std::vector<int> marks;
      for (const BookViewer::Placed& placed : fixture.viewer->Glyphs()) {
        if (placed.kind == BookViewer::Placed::Kind::kGlyph &&
            (fromRight ? placed.x + placed.width > letter->x : placed.x < letter->x + letter->width) &&
            placed.y < letter->y + letter->height) {
          marks.push_back(placed.x);
        }
      }
      const int side = fromRight ? letter->x + letter->width + 8 : letter->x - 8 - 20;
      EXPECT_EQ(marks, (std::vector<int>{side, side + 10})) << which;
    }
  }
}

TEST(BookViewer, BeginsTheFirstLineBesideADropCapThatIsAWholeWordWithTheNextWord) {
  // A drop cap that is a whole word, as "I" or "A" is, has a space after
  // it. The setter leaves that space out of the first line, so the drawer
  // must place the line's glyphs exactly where it places them when the
  // book has no space there.
  const std::vector<std::uint8_t> image = ImageWithAW();
  const ExpectedW w = WBesideTwoLines(image);
  const auto firstLine = [&image](const std::vector<bn::test::BookPiece>& between) {
    BookBlock block = DroppingAW(12);
    block.pieces.insert(block.pieces.end() - 1, between.begin(), between.end());
    Fixture fixture;
    fixture.image = image;
    fixture.Book("book", {{.imported = true, .blocks = {block}}});
    fixture.Start();
    fixture.Settle();
    return fixture.LeftsAt(TopOfLine(0));
  };
  const std::vector<int> joined = firstLine({});
  ASSERT_FALSE(joined.empty());
  EXPECT_EQ(joined.front(), kMargin + w.width);
  EXPECT_EQ(firstLine({BookText(" ")}), joined);
  // Several spaces that arrive in more than one item.
  EXPECT_EQ(firstLine({BookText(" \t"), BookText(" ")}), joined);
}

TEST(BookViewer, DrawsADropCapAfterItFreesItsPageMemoryForAnImportAndAllocatesItAgain) {
  Fixture fixture;
  fixture.image = ImageWithAW();
  fixture.giveUpMemory = true;
  // A chapter that begins with a drop cap, and one that has not been imported
  // and whose EPUB is nowhere. The viewer frees the memory of its pages to
  // import that chapter, and cannot import it.
  fixture.Book("book", {{.imported = true, .blocks = {DroppingAW(12)}}, {.imported = false, .blocks = {}}});
  fixture.Start();
  ASSERT_EQ(fixture.storage.Remove(Fixture::EpubOf("book")), bn::core::StorageStatus::kOk);
  fixture.Settle();
  ASSERT_NE(OwnPicture(*fixture.viewer), nullptr);
  fixture.Go(Button::kDown);
  ASSERT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kNotImported);
  EXPECT_EQ(fixture.viewer->PagesGivenUp(), 1U);
  EXPECT_EQ(fixture.viewer->MemoryGivenUp(), 0U);
  // Back to the capital, which the painter fills after the viewer has freed the
  // painter and allocated it again.
  fixture.Go(Button::kUp);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
  EXPECT_NE(OwnPicture(*fixture.viewer), nullptr);
  EXPECT_EQ(fixture.LinesThatBegin("book: a drop cap").size(), 2U) << fixture.AllLines();
}

TEST(BookViewer, DrawsADropCapAtTheRightOfABlockReadFromRightToLeft) {
  Fixture fixture;
  fixture.image = ImageWithAW();
  const ExpectedW w = WBesideTwoLines(fixture.image);
  BlockStyle style;
  style.has = bn::epub::kBlockDirection;
  style.direction = 1;
  fixture.Book("book", {{.imported = true, .blocks = {DroppingAW(12, style)}}});
  fixture.Start();
  fixture.Settle();
  const BookViewer::Placed* letter = OwnPicture(*fixture.viewer);
  ASSERT_NE(letter, nullptr);
  // Its ink ends at the right of the page's text, 192 pixels from the margin,
  // and the lines beside it, aligned right, end that far short. A line ends
  // where its last letter advances the pen to, 15 pixels from its picture's
  // left edge.
  EXPECT_EQ(letter->x + letter->width, kMargin + 192);
  const std::vector<int> first = fixture.LeftsAt(TopOfLine(0));
  const std::vector<int> third = fixture.LeftsAt(TopOfLine(2));
  ASSERT_FALSE(first.empty());
  ASSERT_FALSE(third.empty());
  EXPECT_EQ(first.back() + 15, kMargin + 192 - w.width);
  EXPECT_EQ(third.back() + 15, kMargin + 192);
}

// A paragraph whose record states a drop cap and which begins with the book's
// first picture, `width` by `height` pixels, followed by words of two x.
BookBlock DroppingAPicture(std::uint16_t width, std::uint16_t height, std::size_t words, BlockStyle style = {}) {
  style.has = static_cast<std::uint16_t>(style.has | bn::epub::kBlockBreaking);
  style.breaking = static_cast<std::uint16_t>(style.breaking | (1U << bn::epub::kBreakDroppedShift));
  std::string text;
  for (std::size_t i = 0; i < words; ++i) {
    text += i == 0 ? "xx" : " xx";
  }
  BookBlock block;
  block.style = style;
  block.pieces = {BookPicture(0, width, height), BookText(text)};
  return block;
}

// A book whose one chapter is `block`, with a first picture of 40 by 60 pixels.
void PutBookWithAPicture(Fixture& fixture, const BookBlock& block) {
  const std::vector<PictureFile> files = {{.name = "OEBPS/a.png", .bytes = LevelsPng(40, 60)}};
  const std::vector<BookChapter> chapters = {{.imported = true, .blocks = {block}}};
  ASSERT_TRUE(
      bn::test::PutPictureBook(fixture.storage, "/books/book.epub", Fixture::BundleOf("book"), files, chapters));
}

TEST(BookViewer, DrawsAPictureThatIsADropCapBesideItsLinesAndBeginsThemAfterIt) {
  Fixture fixture;
  // A picture 60 pixels high in the book stands beside two lines. The lines are
  // 36 apart and the image has no outlines, so the picture is as high as a line
  // and the face's ascent of 24: 60, which is its own height, and 40 wide.
  PutBookWithAPicture(fixture, DroppingAPicture(40, 60, 12));
  fixture.Start();
  fixture.Settle();
  ASSERT_EQ(fixture.viewer->Shown(), 1U);
  // It begins at the margin, with its top as far above the first line's
  // baseline, 26 pixels down, as the ascent, and it stands on the second
  // line's baseline.
  EXPECT_EQ(PictureTop(fixture, kMargin, 40, 60), kMargin + 26 - 24) << fixture.AllLines();
  // The two lines beside it begin after it and a third of the text's size, the
  // first with the words, and the third begins at the margin.
  EXPECT_EQ(fixture.LeftsAt(TopOfLine(0)).front(), kMargin + 40 + 10);
  EXPECT_EQ(fixture.LeftsAt(TopOfLine(1)).front(), kMargin + 40 + 10);
  EXPECT_EQ(fixture.LeftsAt(TopOfLine(2)).front(), kMargin);
  // Every glyph of the page is a letter of the words: the picture is not in a
  // line as the mark for a missing glyph.
  EXPECT_EQ(fixture.viewer->Glyphs().size(), 24U);
  EXPECT_TRUE(fixture.Said("book: 1 picture on the page, ready in ")) << fixture.AllLines();
}

TEST(BookViewer, DrawsAPictureThatIsADropCapAtTheRightOfABlockReadFromRightToLeft) {
  Fixture fixture;
  BlockStyle style;
  style.has = bn::epub::kBlockDirection;
  style.direction = 1;
  PutBookWithAPicture(fixture, DroppingAPicture(40, 60, 12, style));
  fixture.Start();
  fixture.Settle();
  // It ends at the right of the page's text, 192 pixels from the margin, and
  // the lines beside it end 50 short of that. A line ends where its last
  // letter advances the pen to, 15 pixels from its picture's left edge.
  EXPECT_EQ(PictureTop(fixture, kMargin + 192 - 40, 40, 60), kMargin + 26 - 24) << fixture.AllLines();
  const std::vector<int> first = fixture.LeftsAt(TopOfLine(0));
  const std::vector<int> third = fixture.LeftsAt(TopOfLine(2));
  ASSERT_FALSE(first.empty());
  ASSERT_FALSE(third.empty());
  EXPECT_EQ(first.back() + 15, kMargin + 192 - 50);
  EXPECT_EQ(third.back() + 15, kMargin + 192);
}

// A book whose one chapter is `blocks`, with a first picture of `width` by
// `height` pixels.
void PutBookOfPicture(Fixture& fixture, std::uint16_t width, std::uint16_t height,
                      const std::vector<BookBlock>& blocks) {
  const std::vector<PictureFile> files = {{.name = "OEBPS/a.png", .bytes = LevelsPng(width, height)}};
  const std::vector<BookChapter> chapters = {{.imported = true, .blocks = blocks}};
  ASSERT_TRUE(
      bn::test::PutPictureBook(fixture.storage, "/books/book.epub", Fixture::BundleOf("book"), files, chapters));
}

TEST(BookViewer, FitsPicturesAmongTheWordsBesideADropCapAndKeepsTheirWidthOnTheNextPage) {
  // A 40-pixel drop cap and its 10-pixel gap leave 142 of the 192 pixels.
  // The same band appears beside it and again on a page without the capital.
  for (const bool rtl : {false, true}) {
    Fixture fixture;
    BlockStyle style;
    style.has = bn::epub::kBlockDirection;
    style.direction = rtl ? 1 : 0;
    BookBlock block = DroppingAPicture(40, 60, 0, style);
    block.pieces = {BookPicture(0, 40, 60), BookPicture(1, 150, 10), BookText("\nxx\nxx\nxx\nxx\nxx\nxx\nxx\nxx\n"),
                    BookPicture(1, 150, 10), BookText("\nxx\nxx")};
    const std::vector<PictureFile> files = {{.name = "OEBPS/a.png", .bytes = LevelsPng(40, 60)},
                                            {.name = "OEBPS/b.png", .bytes = LevelsPng(142, 9)}};
    ASSERT_TRUE(bn::test::PutPictureBook(fixture.storage, "/books/book.epub", Fixture::BundleOf("book"), files,
                                         {{.imported = true, .blocks = {block}}}));
    fixture.Start();
    fixture.Settle();
    const auto first = fixture.viewer->Lines();
    ASSERT_EQ(first.size(), 9U);
    EXPECT_EQ(first.front().beside, 2);
    EXPECT_FALSE(first.front().Is(bn::layout::kLineOverfull));
    EXPECT_EQ(first.front().width, 142U * 4);
    EXPECT_EQ(PictureTop(fixture, kMargin + (rtl ? 0 : 50), 142, 9), kMargin + 26 - 9) << fixture.AllLines();

    fixture.Go(Button::kDown);
    const auto next = fixture.viewer->Lines();
    ASSERT_FALSE(next.empty());
    EXPECT_EQ(next.front().beside, 0);
    EXPECT_EQ(next.front().width, 142U * 4);
    EXPECT_EQ(PictureTop(fixture, kMargin + (rtl ? 50 : 0), 142, 9), kMargin + 26 - 9) << fixture.AllLines();
  }
}

TEST(BookViewer, SkipsPictureSizeReadsForEarlierPagesOfTheSameBlock) {
  // Make the block long enough that the picture directory and the text
  // near its start do not share the file buffer.
  Fixture fixture;
  BookBlock block;
  for (int i = 0; i < 96; ++i) {
    block.pieces.push_back(BookPicture(0, 8, 8));
    block.pieces.push_back(BookText(" xx xx xx xx xx\n"));
  }
  PutBookOfPicture(fixture, 8, 8, {block});
  fixture.Start();
  fixture.Settle();
  for (int i = 0; i < 8; ++i) {
    fixture.Go(Button::kDown);
  }
  fixture.storage.reads.clear();
  fixture.Go(Button::kDown);
  const auto lines = fixture.viewer->Lines();
  ASSERT_FALSE(lines.empty());
  EXPECT_GT(lines.front().begin, 600U);
  // Allow a trip to the directory and back per line, plus the reads for
  // positioning the reader. Looking up all preceding pictures takes over 90.
  const std::string bundle = Fixture::BundleOf("book");
  const auto count =
      std::ranges::count_if(fixture.storage.reads, [&](const auto& read) { return read.path == bundle; });
  EXPECT_GT(count, 0);
  EXPECT_LE(count, 2 * static_cast<std::ptrdiff_t>(lines.size()) + 4);
}

TEST(BookViewer, TurnsThePageWithBothCellsOfAStackedPictureAndCaptionInEitherOrder) {
  // Six lines leave 136 pixels. Either cell fits alone, but together
  // the plate and its caption need 156 pixels.
  for (const bool first : {true, false}) {
    for (const bool among : {true, false}) {
      Fixture fixture;
      std::vector<BookBlock> blocks(6, BookParagraph("xx"));
      BookBlock plate = BookPictureBlock(0, 180, 120);
      if (among) {
        plate = BookBlock{};
        plate.pieces = {BookPicture(0, 180, 120), BookText(" ")};
      }
      plate.style = InCell(0, first ? 0 : 1);
      const BookBlock caption = BookParagraph("xx", InCell(0, first ? 1 : 0));
      blocks.push_back(first ? plate : caption);
      blocks.push_back(first ? caption : plate);
      PutBookOfPicture(fixture, 180, 120, blocks);
      fixture.Start();
      fixture.Settle();
      EXPECT_EQ(fixture.viewer->Lines().size(), 6U);
      fixture.Go(Button::kDown);
      const auto lines = fixture.viewer->Lines();
      ASSERT_EQ(lines.size(), 2U);
      EXPECT_EQ(lines[0].block, 6U);
      EXPECT_EQ(lines[1].block, 7U);
      EXPECT_EQ(lines[1].top, first ? 120U : 36U);
      fixture.Go(Button::kUp);
      EXPECT_EQ(fixture.viewer->Lines().size(), 6U);
    }
  }
}

TEST(BookViewer, GivesAPictureTooWideToBeADropCapALineOfItsOwn) {
  Fixture fixture;
  // 180 pixels wide, wider than a drop cap may be, so it stands on a line as
  // high as itself, at the margin, and the paragraph's words begin below it.
  PutBookOfPicture(fixture, 180, 60, {DroppingAPicture(180, 60, 12)});
  fixture.Start();
  fixture.Settle();
  ASSERT_EQ(fixture.viewer->Shown(), 1U);
  EXPECT_EQ(PictureTop(fixture, kMargin, 180, 60), kMargin) << fixture.AllLines();
  const std::vector<int> below = fixture.LeftsAt(kMargin + 60 + 26 - 15);
  ASSERT_FALSE(below.empty()) << fixture.AllLines();
  EXPECT_EQ(below.front(), kMargin);
  // Every glyph of the page is a letter of the words.
  EXPECT_EQ(fixture.viewer->Glyphs().size(), 24U);
  EXPECT_TRUE(fixture.Said("book: 1 picture on the page, ready in ")) << fixture.AllLines();
}

TEST(BookViewer, DrawsALargePictureAmongTheWordsOnALineOfItsOwnWithItsCaptionBelowIt) {
  Fixture fixture;
  BookBlock paragraph;
  paragraph.pieces = {BookText("xx xx "), BookPicture(0, 180, 60), BookText(" xx")};
  PutBookOfPicture(fixture, 180, 60, {paragraph});
  fixture.Start();
  fixture.Settle();
  ASSERT_EQ(fixture.viewer->Shown(), 1U);
  // The words before it on the first line; the picture, as high as itself,
  // below them; and the caption on the line below that.
  EXPECT_EQ(fixture.LeftsAt(TopOfLine(0)), (std::vector<int>{kMargin, kMargin + 15, kMargin + 38, kMargin + 53}));
  EXPECT_EQ(PictureTop(fixture, kMargin, 180, 60), kMargin + 36) << fixture.AllLines();
  EXPECT_EQ(fixture.LeftsAt(kMargin + 36 + 60 + 26 - 15), (std::vector<int>{kMargin, kMargin + 15}));
  EXPECT_EQ(fixture.viewer->Glyphs().size(), 6U);
  EXPECT_TRUE(fixture.Said("book: 1 picture on the page, ready in ")) << fixture.AllLines();
}

TEST(BookViewer, FitsAPictureAmongTheWordsToTheIndentOfItsOwnLine) {
  // A half-em indent leaves 177 of 192 pixels on the first line. A
  // hanging indent of the same size leaves 177 on every later line.
  const auto check = [](const char* before, bool hanging, std::size_t line, int side) {
    Fixture fixture;
    BookBlock paragraph;
    paragraph.style.has = bn::epub::kBlockIndent | bn::epub::kBlockMarginLeft;
    paragraph.style.indent = Ems(hanging ? -32 : 32);
    paragraph.style.marginLeft = Ems(hanging ? 32 : 0);
    paragraph.pieces = {BookText(before), BookPicture(0, 192, 192), BookText(" xx")};
    PutBookOfPicture(fixture, 192, 192, {paragraph});
    fixture.Start();
    fixture.Settle();
    ASSERT_GT(fixture.viewer->Lines().size(), line);
    EXPECT_EQ(fixture.viewer->Lines()[line].height, side);
    const std::string size = std::to_string(side);
    EXPECT_TRUE(fixture.Said("book: picture 1 of 1, " + size + "x" + size + ":")) << fixture.AllLines();
  };
  check("xx ", false, 1, 192);
  check("xx ", true, 1, 177);
  check("  ", false, 0, 177);
  check("\n", false, 1, 192);
}

TEST(BookViewer, MovesAPictureAfterSeveralLinesOfTextWithItsTwoLineCaption) {
  Fixture fixture;
  BookBlock paragraph;
  // Six lines and the picture fit, but the caption would be left behind.
  paragraph.pieces = {BookText("xx\nxx\nxx\nxx\nxx\nxx"), BookPicture(0, 180, 120), BookText(" xx xx xx xx xx xx")};
  PutBookOfPicture(fixture, 180, 120, {paragraph});
  fixture.Start();
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->Lines().size(), 6U);
  fixture.Go(Button::kDown);
  ASSERT_EQ(fixture.viewer->Lines().size(), 3U);
  EXPECT_EQ(PictureTop(fixture, kMargin, 180, 120), kMargin) << fixture.AllLines();
  EXPECT_EQ(fixture.viewer->Glyphs().size(), 12U);
  fixture.Go(Button::kUp);
  EXPECT_EQ(fixture.viewer->Lines().size(), 6U);
}

TEST(BookViewer, CountsAPictureThatIsADropCapAsNotPlacedWhereThePageHasEightAlready) {
  Fixture fixture;
  // Eight pictures 27 pixels high, as high together as six lines, and then a
  // paragraph that begins with a ninth as its drop cap.
  const std::vector<PictureFile> files = {{.name = "OEBPS/a.png", .bytes = LevelsPng(40, 60)},
                                          {.name = "OEBPS/b.png", .bytes = LevelsPng(40, 27)}};
  std::vector<BookBlock> blocks(8, BookPictureBlock(1, 40, 27));
  blocks.push_back(DroppingAPicture(40, 60, 4));
  const std::vector<BookChapter> chapters = {{.imported = true, .blocks = blocks}};
  ASSERT_TRUE(
      bn::test::PutPictureBook(fixture.storage, "/books/book.epub", Fixture::BundleOf("book"), files, chapters));
  fixture.Start();
  fixture.Settle();
  ASSERT_EQ(fixture.viewer->Shown(), 1U);
  EXPECT_TRUE(fixture.Said("book: 8 pictures on the page, ready in ")) << fixture.AllLines();
  EXPECT_TRUE(fixture.Said("book: of that page, 1 picture not placed")) << fixture.AllLines();
  // The lines beside it leave its room empty.
  EXPECT_EQ(fixture.LeftsAt(TopOfLine(6)).front(), kMargin + 40 + 10);
  EXPECT_EQ(PictureTop(fixture, kMargin, 40, 60), -1);
}

TEST(BookViewer, DrawsNoDropCapOnAPageThatBeginsPartwayDownTheLinesBesideIt) {
  Fixture fixture;
  fixture.image = ImageWithAW();
  const ExpectedW w = WBesideTwoLines(fixture.image);
  // A paragraph of ten lines that requests to be kept together, one line more
  // than a page holds: two lines of three words beside the capital, and eight
  // of five. A chapter after it, from which to come back.
  BlockStyle keep;
  keep.breaking = bn::epub::kBreakKeepTogether;
  fixture.Book("book", {{.imported = true, .blocks = {DroppingAW(46, keep)}}, Short(1)});
  fixture.Start();
  fixture.Settle();
  ASSERT_NE(OwnPicture(*fixture.viewer), nullptr);
  fixture.Go(Button::kRight);
  ASSERT_EQ(fixture.Where(), "chapter 2 at 0+0");
  // The chapter's last nine lines, the first of which is the second line
  // beside the capital: after the W and three words.
  fixture.Go(Button::kUp);
  ASSERT_EQ(fixture.Where(), "chapter 1 at 0+10");
  ASSERT_EQ(fixture.viewer->Lines().size(), 9U);
  // That line still begins where the capital would end, and the next at the
  // margin, but the capital belongs to the page with the first line.
  EXPECT_EQ(OwnPicture(*fixture.viewer), nullptr);
  EXPECT_EQ(fixture.LeftsAt(TopOfLine(0)).front(), kMargin + w.width);
  EXPECT_EQ(fixture.LeftsAt(TopOfLine(1)).front(), kMargin);
  EXPECT_EQ(fixture.LinesThatBegin("book: a drop cap").size(), 1U) << fixture.AllLines();
}

TEST(BookViewer, SetsTheTextOfAParagraphShorterThanItsDropCapAtTheTopOfItsLine) {
  Fixture fixture;
  fixture.image = ImageWithAW();
  const ExpectedW w = WBesideTwoLines(fixture.image);
  // One line of text beside a capital two lines high: the line is as high as
  // the two, and the paragraph after it begins below them.
  fixture.Book("book", {{.imported = true, .blocks = {DroppingAW(1), BookParagraph("xx")}}});
  fixture.Start();
  fixture.Settle();
  ASSERT_NE(OwnPicture(*fixture.viewer), nullptr);
  EXPECT_EQ(fixture.LeftsAt(TopOfLine(0)), (std::vector<int>{kMargin + w.width, kMargin + w.width + 15}));
  EXPECT_TRUE(fixture.LeftsAt(TopOfLine(1)).empty());
  EXPECT_EQ(fixture.LeftsAt(TopOfLine(2)), (std::vector<int>{kMargin, kMargin + 15}));
}

TEST(BookViewer, LogsWhenThereIsNoRoomLeftForTheLettersOfADropCap) {
  Fixture fixture;
  // A W as wide as it is high, 100 to 800 units across.
  bn::test::ImageOutlines serif;
  serif.role = kSerif;
  serif.style = kRegular;
  serif.glyphs['W'] = {.advance = 800, .bytes = bn::test::OutlineOf({bn::test::BoxContour(100, 0, 800, 700)})};
  fixture.image = bn::test::WithOutlines(bn::test::FontImageBytes(TestFaces()), {serif});
  // A page of 752 by 1152, and paragraphs whose lines are 60 pixels apart, each
  // beginning with a capital of three W. Beside three such lines the capital is
  // over 140 pixels high, so one paragraph's capital uses nearly all the room
  // for a page's letters, and the next has none left.
  fixture.display.Resize({.width = 800, .height = 1200});
  ASSERT_LE(60 * 1000, 30 * kSpacing.mostLineHeight);
  BlockStyle tall;
  tall.has = bn::epub::kBlockLineHeight;
  tall.lineHeight = Ems(128);
  BookBlock first = DroppingAW(2, tall);
  RunStyle larger;
  larger.size = 5000;
  first.pieces[0] = BookStyle(larger);
  first.pieces[1] = BookText("WWW");
  first.style.breaking = static_cast<std::uint16_t>(3U << bn::epub::kBreakDroppedShift);
  BookBlock second = first;
  fixture.Book("book", {{.imported = true, .blocks = {first, second}}});
  fixture.Start();
  fixture.Settle();
  ASSERT_EQ(fixture.viewer->Shown(), 1U);
  std::size_t own = 0;
  std::size_t bytes = 0;
  for (const BookViewer::Placed& placed : fixture.viewer->Glyphs()) {
    if (placed.kind == BookViewer::Placed::Kind::kOwn) {
      ++own;
      bytes += bn::draw::PictureBytes(placed.width, placed.height);
    }
  }
  EXPECT_EQ(own, 3U);
  EXPECT_LE(bytes, BookViewer::kLetterBytes);
  EXPECT_GT(bytes * 2, BookViewer::kLetterBytes);
  EXPECT_TRUE(fixture.Said("3 letters not drawn, no room left")) << fixture.AllLines();
}

TEST(BookViewer, LaysOutInItsLineACapitalTheFaceSettingCannotMakeADropCap) {
  Fixture fixture;
  // The same paragraph in an image with no outlines.
  fixture.Book("book", {{.imported = true, .blocks = {DroppingAW(12)}}});
  fixture.Start();
  fixture.Settle();
  EXPECT_EQ(OwnPicture(*fixture.viewer), nullptr);
  EXPECT_FALSE(fixture.Said("book: a drop cap"));
  // No face has the W, so it is the fallback's mark for a character that a face
  // lacks, and the words follow it on the same line.
  EXPECT_FALSE(fixture.viewer->Glyphs().empty());
  EXPECT_EQ(fixture.viewer->Glyphs().front().x, kMargin);
}

}  // namespace
