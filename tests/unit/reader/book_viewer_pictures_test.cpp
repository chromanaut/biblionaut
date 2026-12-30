#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <iterator>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "bundle_builder.h"
#include "core/utf8.h"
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
using bn::test::viewer::FirstBitmap;
using bn::test::viewer::Fixture;
using bn::test::viewer::InCell;
using bn::test::viewer::kMargin;
using bn::test::viewer::kMostIndent;
using bn::test::viewer::kRegular;
using bn::test::viewer::kSerif;
using bn::test::viewer::kSpacing;
using bn::test::viewer::LevelsPng;
using bn::test::viewer::PictureTop;
using bn::test::viewer::Short;
using bn::test::viewer::TestFaces;
using bn::test::viewer::TopOfLine;

TEST(BookViewer, DrawsAnInlinePictureWhoseSizeIsNotRecordedAsTheMissingGlyphMark) {
  Fixture fixture;
  BookBlock block;
  block.pieces = {BookText("xx"), BookPicture(), BookText("xx")};
  fixture.Book("book", {{.imported = true, .blocks = {block}}});
  fixture.Start();
  fixture.Settle();
  const std::span<const BookViewer::Placed> glyphs = fixture.viewer->Glyphs();
  ASSERT_EQ(glyphs.size(), 5U);
  // The mark is 8 by 12 pixels, and advances the pen by 10.
  EXPECT_EQ(glyphs[2].width, 8);
  EXPECT_EQ(glyphs[2].height, 12);
  EXPECT_EQ(glyphs[2].x, 24 + 30);
  EXPECT_EQ(glyphs[3].x, 24 + 30 + 10);
}

TEST(BookViewer, DrawsASmallInlinePictureInItsLineOnTheBaselineOrFromTheLinesTop) {
  Fixture fixture;
  // Beside text of 30, a picture that the book shows 8 pixels high becomes 15
  // high, and one of 16 becomes 30. The files have those sizes, so the viewer
  // does not scale them.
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
  // Each picture follows the two letters, which are 15 wide each. The line's
  // baseline is 26 below its top. The first picture stands on the baseline. The
  // second is higher than the space above the baseline, so it begins at the
  // line's top.
  EXPECT_EQ(PictureTop(fixture, 24 + 30, 15, 15), 24 + 26 - 15) << fixture.AllLines();
  EXPECT_EQ(PictureTop(fixture, 24 + 30, 30, 30), 24 + 36);
  // Each picture is in the list of glyphs as a bitmap, and the next letters
  // follow it. The viewer draws no mark.
  const std::span<const BookViewer::Placed> glyphs = fixture.viewer->Glyphs();
  ASSERT_EQ(glyphs.size(), 10U);
  EXPECT_EQ(glyphs[2].kind, BookViewer::Placed::Kind::kBitmap);
  EXPECT_EQ(glyphs[2].x, glyphs[1].x + 15);
  EXPECT_EQ(glyphs[2].width, 15);
  EXPECT_EQ(glyphs[3].x, glyphs[1].x + 15 + 15);
  EXPECT_EQ(glyphs[7].kind, BookViewer::Placed::Kind::kBitmap);
  EXPECT_EQ(glyphs[7].x, glyphs[6].x + 15);
  EXPECT_EQ(glyphs[7].height, 30);
  EXPECT_EQ(glyphs[8].x, glyphs[6].x + 15 + 30);
  EXPECT_TRUE(fixture.Said("book: 2 pictures on the page, ready in ")) << fixture.AllLines();
}

// Returns whether the panel shows a test picture of `width` by `height` pixels
// with its top left corner at `left`, `top`.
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

TEST(BookViewer, DrawsEverySmallInlinePictureOfAPageWithMoreThanEight) {
  Fixture fixture;
  // Twelve different pictures, and then the first again twenty times, each 15
  // by 15 beside text of 30.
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
  // Each picture is a bitmap. The viewer makes the first picture's bitmap once,
  // and the panel shows every picture where it is placed.
  std::size_t placed = 0;
  for (const BookViewer::Placed& glyph : fixture.viewer->Glyphs()) {
    if (glyph.kind == BookViewer::Placed::Kind::kBitmap) {
      ++placed;
      EXPECT_TRUE(ShowsPictureAt(fixture, glyph.x, glyph.y, 15, 15)) << glyph.x << "," << glyph.y;
    }
  }
  EXPECT_EQ(placed, 32U);
  EXPECT_EQ(fixture.LinesThatBegin("book: picture ").size(), 12U) << fixture.AllLines();
  EXPECT_TRUE(fixture.Said("book: 12 pictures on the page, ready in ")) << fixture.AllLines();
}

// Returns whether the panel is white between `left` and `right`, and between
// `top` and `bottom`.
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
  // The text is 192 wide and begins at 24.
  const int centred = PictureTop(fixture, 24 + ((192 - 40) / 2), 40, 30);
  const int right = PictureTop(fixture, 24 + 192 - 40, 40, 30);
  const int left = PictureTop(fixture, 24, 40, 30);
  // The pictures are below the line of text, one below another, and each line
  // is as high as its picture.
  EXPECT_EQ(centred, 24 + 36) << fixture.AllLines();
  EXPECT_EQ(right, centred + 30);
  EXPECT_EQ(left, right + 30);
  // Nothing is drawn beside them.
  EXPECT_TRUE(WhiteBetween(fixture, 0, 100, 60, 90));
  EXPECT_TRUE(WhiteBetween(fixture, 140, 240, 60, 90));
  EXPECT_TRUE(fixture.Said("book: the viewer reads its pictures from /books/book.epub")) << fixture.AllLines();
  // The viewer logs each picture once. It makes the first, and finds the others
  // in the cache.
  const std::vector<std::string> said = fixture.LinesThatBegin("book: picture ");
  ASSERT_EQ(said.size(), 3U) << fixture.AllLines();
  EXPECT_EQ(said[0].rfind("book: picture 1 of 1, 40x30: made from a PNG, gray, read at 40x30 in ", 0), 0U) << said[0];
  EXPECT_EQ(said[1], "book: picture 1 of 1, 40x30: from the cache");
  EXPECT_EQ(said[2], "book: picture 1 of 1, 40x30: from the cache");
  EXPECT_TRUE(fixture.Said("book: 3 pictures on the page, ready in ")) << fixture.AllLines();
  // The card has only this book. The viewer opens it again from the library.
  EXPECT_EQ(fixture.CardBooks().size(), 1U);
  ASSERT_TRUE(fixture.Choose({"Library", "book"}));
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
  // The panel has ink inside the picture's box, and none outside it.
  EXPECT_FALSE(WhiteBetween(fixture, 24, 216, 24, 72));
  EXPECT_TRUE(WhiteBetween(fixture, 0, 24, 0, 400));
  EXPECT_TRUE(WhiteBetween(fixture, 216, 240, 0, 400));
  EXPECT_TRUE(WhiteBetween(fixture, 24, 216, 72, 400));
  fixture.Go(Button::kDown);
  fixture.Go(Button::kUp);
  said = fixture.LinesThatBegin("book: picture ");
  ASSERT_EQ(said.size(), 2U) << fixture.AllLines();
  EXPECT_EQ(said[1], "book: picture 1 of 1, 192x48: from the cache");
  EXPECT_FALSE(WhiteBetween(fixture, 24, 216, 24, 72));
}

// Shows a book of one chapter with a table row of two cells: the words "xx",
// and `cell`. The cell's picture is `width` by `height` pixels.
void ShowTableRow(Fixture& fixture, std::uint16_t width, std::uint16_t height, BookBlock cell) {
  cell.style = InCell(0, 1, cell.style);
  const std::vector<PictureFile> files = {{.name = "a.png", .bytes = LevelsPng(width, height)}};
  const std::vector<BookChapter> chapters = {{.imported = true, .blocks = {BookParagraph("xx", InCell(0, 0)), cell}}};
  ASSERT_TRUE(
      bn::test::PutPictureBook(fixture.storage, "/books/book.epub", Fixture::BundleOf("book"), files, chapters));
  fixture.Start();
  fixture.Settle();
}

TEST(BookViewer, LaysOutATableRowInOrderWhereAnInlinePictureIsWiderThanItsCell) {
  // A plate beside its caption. The second of two columns of 88 pixels has a
  // picture of 400 by 100, which would be 88 by 22 on a line of its own. So the
  // viewer lays out the row in order: first the caption, and below it the
  // picture across the page, 192 by 48.
  Fixture fixture;
  BookBlock plate;
  plate.pieces = {BookPicture(0, 400, 100), BookText(" ")};
  ShowTableRow(fixture, 400, 100, plate);
  const std::vector<std::string> said = fixture.LinesThatBegin("book: picture ");
  ASSERT_EQ(said.size(), 1U) << fixture.AllLines();
  EXPECT_EQ(said[0].rfind("book: picture 1 of 1, 192x48: made from a PNG", 0), 0U) << said[0];
  EXPECT_EQ(fixture.LeftsAt(TopOfLine(0)), (std::vector<int>{24, 39}));
  // The panel has ink inside the picture's box, and none beside the caption or
  // below the box.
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
  // Both pictures are 88 pixels wide at the page's height of 352 pixels. If the
  // viewer first scaled the shorter one to a width of 88, it would lose a pixel
  // of height.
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
  // The row has two columns of 88 pixels, and the second begins at 103. A
  // picture of 60 by 40 fits into the second. The viewer draws it there at its
  // own size, at the top of the row. It does so for a block picture, and for an
  // inline picture on a line of its own.
  for (const bool isInline : {false, true}) {
    Fixture fixture;
    BookBlock cell = BookPictureBlock(0, 60, 40);
    if (isInline) {
      cell = BookBlock{};
      cell.pieces = {BookPicture(0, 60, 40), BookText(" ")};
    }
    ShowTableRow(fixture, 60, 40, cell);
    const std::vector<std::string> said = fixture.LinesThatBegin("book: picture ");
    ASSERT_EQ(said.size(), 1U) << fixture.AllLines();
    EXPECT_EQ(said[0].rfind("book: picture 1 of 1, 60x40: made from a PNG", 0), 0U) << said[0];
    EXPECT_EQ(fixture.LeftsAt(TopOfLine(0)), (std::vector<int>{24, 39})) << isInline;
    EXPECT_EQ(PictureTop(fixture, 24 + 103, 60, 40), kMargin) << isInline;
    EXPECT_TRUE(WhiteBetween(fixture, 0, 240, kMargin + 40, 400)) << isInline;
  }
}

TEST(BookViewer, DrawsASmallInlinePictureInATableCellNoWiderThanTheCell) {
  // The second of two columns of 88 pixels, which begins at 103, has a picture
  // that the book shows 150 by 10. Beside text of 30, it would be 285 by 19.
  // The viewer keeps the row side by side. It draws the picture 88 by 6, as
  // wide as the cell, on the baseline of the cell's line.
  Fixture fixture;
  BookBlock cell;
  cell.pieces = {BookPicture(0, 150, 10)};
  ShowTableRow(fixture, 88, 6, cell);
  const std::vector<std::string> said = fixture.LinesThatBegin("book: picture ");
  ASSERT_EQ(said.size(), 1U) << fixture.AllLines();
  EXPECT_EQ(said[0].rfind("book: picture 1 of 1, 88x6, inline: made from a PNG in ", 0), 0U) << said[0];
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
  // Remove the EPUB after the viewer has listed the books, so that the viewer
  // opens the bundle without comparing it with the EPUB.
  fixture.Start();
  ASSERT_EQ(fixture.storage.Remove("/books/book.epub"), bn::core::StorageStatus::kOk);
  fixture.Settle();
  const std::vector<std::string> said = fixture.LinesThatBegin("book: picture ");
  ASSERT_EQ(said.size(), 1U) << fixture.AllLines();
  EXPECT_EQ(said[0], "book: picture 1 of 1, 40x30: not shown, the viewer did not find its EPUB");
  EXPECT_TRUE(WhiteBetween(fixture, 24, 64, 24, 54));
  // The viewer shows the text below the picture's place.
  ASSERT_EQ(fixture.PagesSaid().size(), 1U);
  EXPECT_EQ(fixture.LeftsAt(24 + 30 + 26 - 15).size(), 2U) << fixture.AllLines();
}

TEST(BookViewer, AbandonsMakingAPagesPicturesForAPressAndMakesThemWhenThePageReturns) {
  Fixture fixture;
  const std::vector<PictureFile> files = {{.name = "a.png", .bytes = LevelsPng(40, 30)}};
  const std::vector<BookChapter> chapters = {
      Short(1), {.imported = true, .blocks = {BookPictureBlock(0, 40, 30)}}, Short(1)};
  ASSERT_TRUE(
      bn::test::PutPictureBook(fixture.storage, "/books/book.epub", Fixture::BundleOf("book"), files, chapters));
  fixture.Start();
  fixture.Settle();
  // Press Down for the page with the picture, and press it again once the viewer
  // has begun to make the picture. The viewer then abandons that page for the
  // next one.
  fixture.clock.step = 30000;
  fixture.Press(Button::kDown);
  const auto begun = [&fixture] {
    return std::ranges::any_of(fixture.storage.reads, [](const auto& read) { return read.path == "/books/book.epub"; });
  };
  fixture.storage.reads.clear();
  for (int turn = 0; turn < 1000 && !begun(); ++turn) {
    fixture.switcher->Tick();
  }
  ASSERT_TRUE(begun()) << fixture.AllLines();
  fixture.Press(Button::kDown);
  fixture.clock.step = 10;
  fixture.Settle();
  EXPECT_EQ(fixture.PagesSaid(), (std::vector<std::string>{"chapter 1 at 0+0", "chapter 3 at 0+0"}))
      << fixture.AllLines();
  EXPECT_TRUE(fixture.LinesThatBegin("book: picture ").empty()) << fixture.AllLines();
  // The viewer kept nothing of the picture, and makes it when Up shows its
  // page.
  fixture.Go(Button::kUp);
  const std::vector<std::string> said = fixture.LinesThatBegin("book: picture ");
  ASSERT_EQ(said.size(), 1U) << fixture.AllLines();
  EXPECT_EQ(said[0].rfind("book: picture 1 of 1, 40x30: made from ", 0), 0U) << said[0];
  EXPECT_EQ(PictureTop(fixture, 24, 40, 30), 24);
}

TEST(BookViewer, SkipsAPendingPageWithoutShowingItWhenThePressAfterGoesTheSameWay) {
  Fixture fixture;
  // A page of nine lines, then a page that begins with a picture, and then
  // another page.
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
  // Press Down, and press it again while the viewer looks for that page.
  fixture.clock.step = 30000;
  fixture.Press(Button::kDown);
  fixture.viewer->Tick();
  fixture.Press(Button::kDown);
  fixture.clock.step = 10;
  fixture.Settle();
  // The viewer laid out the page with the picture only to find the start of the
  // next page. It did not show that page, so it did not make the picture.
  ASSERT_EQ(fixture.PagesSaid().size(), 2U) << fixture.AllLines();
  EXPECT_NE(fixture.PagesSaid()[1], "chapter 1 at 9+0");
  EXPECT_TRUE(fixture.LinesThatBegin("book: picture ").empty()) << fixture.AllLines();
  // Up shows that page, and the viewer then makes its picture.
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

// Returns an image of TestFaces() with outlines of two letters for the regular
// serif, at 1,000 units to the em. The W is a box 700 high, from 100 to 600
// across. The Q is the same box with a tail that reaches 400 units below the
// baseline. An acute is a box that the font draws before the pen.
std::vector<std::uint8_t> ImageWithAW() {
  bn::test::ImageOutlines serif;
  serif.role = kSerif;
  serif.style = kRegular;
  serif.glyphs['W'] = {.advance = 700, .bytes = bn::test::OutlineOf({bn::test::BoxContour(100, 0, 600, 700)})};
  serif.glyphs['Q'] = {.advance = 700, .bytes = bn::test::OutlineOf({bn::test::BoxContour(100, -400, 600, 700)})};
  serif.glyphs[0x301] = {.advance = 0, .bytes = bn::test::OutlineOf({bn::test::BoxContour(-300, 600, -200, 750)})};
  return bn::test::WithOutlines(bn::test::FontImageBytes(TestFaces()), {serif});
}

// Returns a paragraph that begins with a drop cap, followed by `words` words of
// two x. The drop cap is a W three times the size of the text, or the characters
// of `capital`.
BookBlock DroppingAW(std::size_t words, BlockStyle style = {}, std::string_view capital = "W") {
  const auto characters = static_cast<unsigned>(
      std::ranges::count_if(capital, [](char byte) { return !bn::core::ContinuesCharacter(byte); }));
  style.has = static_cast<std::uint16_t>(style.has | bn::epub::kBlockBreaking);
  style.breaking = static_cast<std::uint16_t>(style.breaking | (characters << bn::epub::kBreakDroppedShift));
  RunStyle large;
  large.size = 3000;
  std::string text;
  for (std::size_t i = 0; i < words; ++i) {
    text += i == 0 ? "xx" : " xx";
  }
  BookBlock block;
  block.style = style;
  block.pieces = {BookStyle(large), BookText(std::string(capital)), BookStyle(RunStyle{}), BookText(text)};
  return block;
}

// The measures of the W beside two lines of the serif at 30, which are 36
// pixels apart. Capitals at the letter's size are as high as one line plus the
// text's capitals, which are 21 pixels high.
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
  // The width of the letter's ink, plus a third of the size of the text.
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

  // The letter's ink begins at the margin. The letter stands on the baseline of
  // the second line, 36 pixels below that of the first, which is 26 pixels
  // down.
  const BookViewer::Placed* letter = FirstBitmap(*fixture.viewer);
  ASSERT_NE(letter, nullptr);
  EXPECT_EQ(letter->x, kMargin);
  EXPECT_EQ(letter->width, w.measures.width);
  EXPECT_EQ(letter->height, w.measures.height);
  EXPECT_EQ(letter->y, kMargin + 26 + 36 - w.measures.top);
  // The two lines beside the letter begin after it. The first begins with the
  // words, and not with the W. The third begins at the margin.
  EXPECT_EQ(fixture.LeftsAt(TopOfLine(0)).front(), kMargin + w.width);
  EXPECT_EQ(fixture.LeftsAt(TopOfLine(1)).front(), kMargin + w.width);
  EXPECT_EQ(fixture.LeftsAt(TopOfLine(2)).front(), kMargin);
  EXPECT_TRUE(fixture.Said("book: a drop cap beside 2 lines, " + std::to_string(w.measures.width) + " pixels across"));
  // The panel shows full ink in the middle of the letter.
  EXPECT_EQ(fixture.display.LevelAt(static_cast<std::size_t>(letter->x + (letter->width / 2)),
                                    static_cast<std::size_t>(letter->y + (letter->height / 2))),
            0);
}

TEST(BookViewer, DrawsTheCombiningMarkOfADropCapAboveItsLetter) {
  Fixture fixture;
  fixture.image = ImageWithAW();
  const ExpectedW w = WBesideTwoLines(fixture.image);
  fixture.Book("book", {{.imported = true, .blocks = {DroppingAW(12, {}, "W\u0301")}}});
  fixture.Start();
  fixture.Settle();
  ASSERT_EQ(fixture.viewer->Shown(), 1U);
  std::vector<BookViewer::Placed> bitmaps;
  std::ranges::copy_if(fixture.viewer->Glyphs(), std::back_inserter(bitmaps),
                       [](const auto& placed) { return placed.kind == BookViewer::Placed::Kind::kBitmap; });
  ASSERT_EQ(bitmaps.size(), 2U);
  const BookViewer::Placed& letter = bitmaps[0];
  const BookViewer::Placed& acute = bitmaps[1];
  // The W is where it is without a mark, with the same lines beside it.
  EXPECT_EQ(letter.x, kMargin);
  EXPECT_EQ(letter.y, kMargin + 26 + 36 - w.measures.top);
  EXPECT_EQ(fixture.LeftsAt(TopOfLine(0)).front(), kMargin + w.width);
  EXPECT_EQ(fixture.LeftsAt(TopOfLine(2)).front(), kMargin);
  // The acute is above the W, on its middle.
  EXPECT_LT(acute.y + acute.height, letter.y);
  EXPECT_NEAR((2 * acute.x) + acute.width, (2 * letter.x) + letter.width, 1);
}

TEST(BookViewer, BeginsOneMoreLineAfterADropCapWhoseTailReachesIntoIt) {
  Fixture fixture;
  fixture.image = ImageWithAW();
  // The Q is as large as a capital beside two lines. Its tail reaches into the
  // third line, and not into the fourth.
  const ExpectedW q = WBesideTwoLines(fixture.image, 'Q');
  const int tail = q.measures.height - q.measures.top;
  ASSERT_GT(tail, 36 - 26) << "the tail ends above the third line's text";
  ASSERT_LE(tail, 36);
  fixture.Book("book", {{.imported = true, .blocks = {DroppingAW(24, {}, "Q")}}});
  fixture.Start();
  fixture.Settle();
  ASSERT_EQ(fixture.viewer->Shown(), 1U);

  // The Q stands on the baseline of the second line, as a capital without a
  // tail does. Its tail is below that baseline.
  const BookViewer::Placed* letter = FirstBitmap(*fixture.viewer);
  ASSERT_NE(letter, nullptr);
  EXPECT_EQ(letter->x, kMargin);
  EXPECT_EQ(letter->height, q.measures.height);
  EXPECT_EQ(letter->y, kMargin + 26 + 36 - q.measures.top);
  // Three lines begin after the Q, and the fourth begins at the margin.
  EXPECT_EQ(fixture.LeftsAt(TopOfLine(0)).front(), kMargin + q.width);
  EXPECT_EQ(fixture.LeftsAt(TopOfLine(1)).front(), kMargin + q.width);
  EXPECT_EQ(fixture.LeftsAt(TopOfLine(2)).front(), kMargin + q.width);
  EXPECT_EQ(fixture.LeftsAt(TopOfLine(3)).front(), kMargin);
  // No glyph of the text overlaps the Q's bitmap.
  for (const BookViewer::Placed& placed : fixture.viewer->Glyphs()) {
    if (placed.kind != BookViewer::Placed::Kind::kBitmap) {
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
  // The style indents the first line by half the size of the text, 15 pixels. A
  // paragraph with a drop cap does not use that indent.
  BlockStyle indented;
  indented.has = bn::epub::kBlockIndent;
  indented.indent = Ems(32);
  ASSERT_LE(15, kMostIndent);
  fixture.Book("book", {{.imported = true, .blocks = {DroppingAW(12, indented), BookParagraph("xx", indented)}}});
  fixture.Start();
  fixture.Settle();
  const BookViewer::Placed* letter = FirstBitmap(*fixture.viewer);
  ASSERT_NE(letter, nullptr);
  EXPECT_EQ(letter->x, kMargin);
  EXPECT_EQ(fixture.LeftsAt(TopOfLine(0)).front(), kMargin + w.width);
  EXPECT_EQ(fixture.LeftsAt(TopOfLine(1)).front(), kMargin + w.width);
  // The next paragraph has no drop cap, so it uses the indent.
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
  // A list item that begins with a drop cap, 40 CSS pixels from the edge of the
  // page's text. Its first line has an indent of 15 pixels, a hanging indent of
  // 15, or none. The drop cap begins where the item's later lines begin. The
  // marker "7.", two marks of 10 pixels each, ends a space of 8 pixels before
  // that.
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
      const BookViewer::Placed* letter = FirstBitmap(*fixture.viewer);
      ASSERT_NE(letter, nullptr) << which;
      // The marks are the only glyphs outside the drop cap.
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
  // A drop cap that is a whole word, such as "I" or "A", has a space after it.
  // The setter leaves that space out of the first line. So the drawer must
  // place the line's glyphs exactly where it places them in a book without the
  // space.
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
  // Several spaces, in more than one item.
  EXPECT_EQ(firstLine({BookText(" \t"), BookText(" ")}), joined);
}

TEST(BookViewer, DrawsADropCapAfterItFreesItsPageMemoryForAnImportAndAllocatesItAgain) {
  Fixture fixture;
  fixture.image = ImageWithAW();
  fixture.giveUpMemory = true;
  // The first chapter begins with a drop cap. The second is not imported, and
  // its EPUB is not on the card. The viewer frees the memory of its pages to
  // import the second chapter, and then cannot import it.
  fixture.Book("book", {{.imported = true, .blocks = {DroppingAW(12)}}, {.imported = false, .blocks = {}}});
  fixture.Start();
  ASSERT_EQ(fixture.storage.Remove(Fixture::EpubOf("book")), bn::core::StorageStatus::kOk);
  fixture.Settle();
  ASSERT_NE(FirstBitmap(*fixture.viewer), nullptr);
  fixture.Go(Button::kDown);
  ASSERT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kNotImported);
  EXPECT_EQ(fixture.viewer->PagesGivenUp(), 1U);
  EXPECT_EQ(fixture.viewer->MemoryGivenUp(), 0U);
  // Up shows the drop cap again. The viewer has freed its letter painter and
  // allocated it again since.
  fixture.Go(Button::kUp);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
  EXPECT_NE(FirstBitmap(*fixture.viewer), nullptr);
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
  const BookViewer::Placed* letter = FirstBitmap(*fixture.viewer);
  ASSERT_NE(letter, nullptr);
  // The letter's ink ends at the right edge of the page's text, 192 pixels from
  // the margin. The lines beside it are aligned right, and end before it. A
  // line ends where the pen is after its last letter, 15 pixels from the left
  // edge of that letter's bitmap.
  EXPECT_EQ(letter->x + letter->width, kMargin + 192);
  const std::vector<int> first = fixture.LeftsAt(TopOfLine(0));
  const std::vector<int> third = fixture.LeftsAt(TopOfLine(2));
  ASSERT_FALSE(first.empty());
  ASSERT_FALSE(third.empty());
  EXPECT_EQ(first.back() + 15, kMargin + 192 - w.width);
  EXPECT_EQ(third.back() + 15, kMargin + 192);
}

// Returns a paragraph with a drop cap that is the book's first picture, `width`
// by `height` pixels, followed by `words` words of two x.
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

// Puts a book on the card whose one chapter is `block`. Its first picture is 40
// by 60 pixels.
void PutBookWithAPicture(Fixture& fixture, const BookBlock& block) {
  const std::vector<PictureFile> files = {{.name = "OEBPS/a.png", .bytes = LevelsPng(40, 60)}};
  const std::vector<BookChapter> chapters = {{.imported = true, .blocks = {block}}};
  ASSERT_TRUE(
      bn::test::PutPictureBook(fixture.storage, "/books/book.epub", Fixture::BundleOf("book"), files, chapters));
}

TEST(BookViewer, DrawsAPictureThatIsADropCapBesideItsLinesAndBeginsThemAfterIt) {
  Fixture fixture;
  // A picture that is 60 pixels high in the book stands beside two lines. The
  // lines are 36 apart, and the image has no outlines. So the picture is as
  // high as one line plus the face's ascent of 24. That is 60, its own height,
  // and it is 40 wide.
  PutBookWithAPicture(fixture, DroppingAPicture(40, 60, 12));
  fixture.Start();
  fixture.Settle();
  ASSERT_EQ(fixture.viewer->Shown(), 1U);
  // The picture begins at the margin, and stands on the baseline of the second
  // line. Its top is as far above the first line's baseline, which is 26 pixels
  // down, as the ascent.
  EXPECT_EQ(PictureTop(fixture, kMargin, 40, 60), kMargin + 26 - 24) << fixture.AllLines();
  // The two lines beside the picture begin after it and a gap of a third of the
  // text's size. The first begins with the words. The third begins at the
  // margin.
  EXPECT_EQ(fixture.LeftsAt(TopOfLine(0)).front(), kMargin + 40 + 10);
  EXPECT_EQ(fixture.LeftsAt(TopOfLine(1)).front(), kMargin + 40 + 10);
  EXPECT_EQ(fixture.LeftsAt(TopOfLine(2)).front(), kMargin);
  // Every glyph of the page is a letter of the words, so the line has no mark
  // for a missing glyph in the picture's place.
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
  // The picture ends at the right edge of the page's text, 192 pixels from the
  // margin. The lines beside it end 50 pixels before that edge. A line ends
  // where the pen is after its last letter, 15 pixels from the left edge of
  // that letter's bitmap.
  EXPECT_EQ(PictureTop(fixture, kMargin + 192 - 40, 40, 60), kMargin + 26 - 24) << fixture.AllLines();
  const std::vector<int> first = fixture.LeftsAt(TopOfLine(0));
  const std::vector<int> third = fixture.LeftsAt(TopOfLine(2));
  ASSERT_FALSE(first.empty());
  ASSERT_FALSE(third.empty());
  EXPECT_EQ(first.back() + 15, kMargin + 192 - 50);
  EXPECT_EQ(third.back() + 15, kMargin + 192);
}

// Puts a book on the card whose one chapter is `blocks`. Its first picture is
// `width` by `height` pixels.
void PutBookOfPicture(Fixture& fixture, std::uint16_t width, std::uint16_t height,
                      const std::vector<BookBlock>& blocks) {
  const std::vector<PictureFile> files = {{.name = "OEBPS/a.png", .bytes = LevelsPng(width, height)}};
  const std::vector<BookChapter> chapters = {{.imported = true, .blocks = blocks}};
  ASSERT_TRUE(
      bn::test::PutPictureBook(fixture.storage, "/books/book.epub", Fixture::BundleOf("book"), files, chapters));
}

TEST(BookViewer, FitsInlinePicturesBesideADropCapAndKeepsTheirWidthOnTheNextPage) {
  // A drop cap of 40 pixels and its gap of 10 leave 142 of the 192 pixels. The
  // second picture appears beside the drop cap, and again on a page without it.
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
  // Make the block so long that the picture directory and the text near the
  // block's start do not share the file buffer.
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
  // Allow two reads for each line, to the directory and back, plus the reads
  // that position the segment reader. A lookup of all earlier pictures would
  // take over 90.
  const std::string bundle = Fixture::BundleOf("book");
  const auto count =
      std::ranges::count_if(fixture.storage.reads, [&](const auto& read) { return read.path == bundle; });
  EXPECT_GT(count, 0);
  EXPECT_LE(count, 2 * static_cast<std::ptrdiff_t>(lines.size()) + 4);
}

TEST(BookViewer, TurnsThePageWithBothCellsOfAStackedPictureAndCaptionInEitherOrder) {
  // Six lines leave 136 pixels. Each cell fits alone, but the plate and its
  // caption together need 156 pixels.
  for (const bool first : {true, false}) {
    for (const bool isInline : {true, false}) {
      Fixture fixture;
      std::vector<BookBlock> blocks(6, BookParagraph("xx"));
      BookBlock plate = BookPictureBlock(0, 180, 120);
      if (isInline) {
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
  // The picture is 180 pixels wide, wider than a drop cap may be. So it has a
  // line of its own height, at the margin, and the paragraph's words begin
  // below it.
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

TEST(BookViewer, DrawsALargeInlinePictureOnALineOfItsOwnWithItsCaptionBelowIt) {
  Fixture fixture;
  BookBlock paragraph;
  paragraph.pieces = {BookText("xx xx "), BookPicture(0, 180, 60), BookText(" xx")};
  PutBookOfPicture(fixture, 180, 60, {paragraph});
  fixture.Start();
  fixture.Settle();
  ASSERT_EQ(fixture.viewer->Shown(), 1U);
  // The words before the picture are on the first line. The picture is below
  // them, on a line of its own height, and the caption is on the next line.
  EXPECT_EQ(fixture.LeftsAt(TopOfLine(0)), (std::vector<int>{kMargin, kMargin + 15, kMargin + 38, kMargin + 53}));
  EXPECT_EQ(PictureTop(fixture, kMargin, 180, 60), kMargin + 36) << fixture.AllLines();
  EXPECT_EQ(fixture.LeftsAt(kMargin + 36 + 60 + 26 - 15), (std::vector<int>{kMargin, kMargin + 15}));
  EXPECT_EQ(fixture.viewer->Glyphs().size(), 6U);
  EXPECT_TRUE(fixture.Said("book: 1 picture on the page, ready in ")) << fixture.AllLines();
}

TEST(BookViewer, FitsAnInlinePictureToTheIndentOfItsOwnLine) {
  // A half-em indent leaves 177 of 192 pixels on the first line. A hanging
  // indent of the same size leaves 177 on every later line.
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
  // Six lines and the picture fit, but the caption does not.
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
  // Eight pictures 27 pixels high, together as high as six lines, and then a
  // paragraph whose drop cap is a ninth picture.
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
  // The lines beside the ninth picture leave its space empty.
  EXPECT_EQ(fixture.LeftsAt(TopOfLine(6)).front(), kMargin + 40 + 10);
  EXPECT_EQ(PictureTop(fixture, kMargin, 40, 60), -1);
}

TEST(BookViewer, DrawsNoDropCapOnAPageThatBeginsPartwayDownTheLinesBesideIt) {
  Fixture fixture;
  fixture.image = ImageWithAW();
  const ExpectedW w = WBesideTwoLines(fixture.image);
  // The first chapter is a paragraph of ten lines, one more than a page holds,
  // whose style keeps it together. Two lines of three words are beside the drop
  // cap, and eight lines have five words. The test returns to it from a second
  // chapter.
  BlockStyle keep;
  keep.breaking = bn::epub::kBreakKeepTogether;
  fixture.Book("book", {{.imported = true, .blocks = {DroppingAW(46, keep)}}, Short(1)});
  fixture.Start();
  fixture.Settle();
  ASSERT_NE(FirstBitmap(*fixture.viewer), nullptr);
  fixture.Go(Button::kRight);
  ASSERT_EQ(fixture.Where(), "chapter 2 at 0+0");
  // Up shows the chapter's last nine lines. The first of them is the second
  // line beside the drop cap, after the W and three words.
  fixture.Go(Button::kUp);
  ASSERT_EQ(fixture.Where(), "chapter 1 at 0+10");
  ASSERT_EQ(fixture.viewer->Lines().size(), 9U);
  // That line still begins where the drop cap would end, and the next begins at
  // the margin. The drop cap belongs to the page with the first line.
  EXPECT_EQ(FirstBitmap(*fixture.viewer), nullptr);
  EXPECT_EQ(fixture.LeftsAt(TopOfLine(0)).front(), kMargin + w.width);
  EXPECT_EQ(fixture.LeftsAt(TopOfLine(1)).front(), kMargin);
  EXPECT_EQ(fixture.LinesThatBegin("book: a drop cap").size(), 1U) << fixture.AllLines();
}

TEST(BookViewer, SetsTheTextOfAParagraphShorterThanItsDropCapAtTheTopOfItsLine) {
  Fixture fixture;
  fixture.image = ImageWithAW();
  const ExpectedW w = WBesideTwoLines(fixture.image);
  // One line of text beside a drop cap of two lines. The line is as high as
  // two, and the next paragraph begins below it.
  fixture.Book("book", {{.imported = true, .blocks = {DroppingAW(1), BookParagraph("xx")}}});
  fixture.Start();
  fixture.Settle();
  ASSERT_NE(FirstBitmap(*fixture.viewer), nullptr);
  EXPECT_EQ(fixture.LeftsAt(TopOfLine(0)), (std::vector<int>{kMargin + w.width, kMargin + w.width + 15}));
  EXPECT_TRUE(fixture.LeftsAt(TopOfLine(1)).empty());
  EXPECT_EQ(fixture.LeftsAt(TopOfLine(2)), (std::vector<int>{kMargin, kMargin + 15}));
}

TEST(BookViewer, LogsWhenThereIsNoRoomLeftForTheLettersOfADropCap) {
  Fixture fixture;
  // A W as wide as it is high, from 100 to 800 units across.
  bn::test::ImageOutlines serif;
  serif.role = kSerif;
  serif.style = kRegular;
  serif.glyphs['W'] = {.advance = 800, .bytes = bn::test::OutlineOf({bn::test::BoxContour(100, 0, 800, 700)})};
  fixture.image = bn::test::WithOutlines(bn::test::FontImageBytes(TestFaces()), {serif});
  // The page is 752 by 1152. Each paragraph has lines 60 pixels apart and
  // begins with a drop cap of three W. Beside three such lines, the drop cap is
  // over 140 pixels high. So the drop cap of one paragraph uses nearly all the
  // memory for a page's letters, and none is left for the next.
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
  std::size_t bitmaps = 0;
  std::size_t bytes = 0;
  for (const BookViewer::Placed& placed : fixture.viewer->Glyphs()) {
    if (placed.kind == BookViewer::Placed::Kind::kBitmap) {
      ++bitmaps;
      bytes += bn::draw::PictureBytes(placed.width, placed.height);
    }
  }
  EXPECT_EQ(bitmaps, 3U);
  EXPECT_LE(bytes, BookViewer::kBitmapBytes);
  EXPECT_GT(bytes * 2, BookViewer::kBitmapBytes);
  EXPECT_TRUE(fixture.Said("3 letters not drawn, no room left")) << fixture.AllLines();
}

TEST(BookViewer, LaysOutInItsLineACapitalTheFaceSettingCannotMakeADropCap) {
  Fixture fixture;
  // The same paragraph, with an image that has no outlines.
  fixture.Book("book", {{.imported = true, .blocks = {DroppingAW(12)}}});
  fixture.Start();
  fixture.Settle();
  EXPECT_EQ(FirstBitmap(*fixture.viewer), nullptr);
  EXPECT_FALSE(fixture.Said("book: a drop cap"));
  // No face has the W, so the fallback's mark for a missing character replaces
  // it, and the words follow on the same line.
  EXPECT_FALSE(fixture.viewer->Glyphs().empty());
  EXPECT_EQ(fixture.viewer->Glyphs().front().x, kMargin);
}

}  // namespace
