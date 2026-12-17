#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "bundle_builder.h"
#include "core/power.h"
#include "epub/css.h"
#include "epub/import_reason.h"
#include "epub/segment.h"
#include "font_image.h"
#include "picture_books.h"
#include "reader/battery_level.h"
#include "reader/book_viewer.h"
#include "reader/chapter_titles.h"
#include "reader/menu_drawer.h"
#include "reader/settings_file.h"
#include "storage_fakes.h"
#include "test_books.h"
#include "viewer_fixture.h"

// The lines that the book viewer draws above and below a page: the titles, the
// battery's charge and the page's number.

namespace {

using bn::core::Button;
using bn::core::RefreshMode;
using bn::layout::ChapterPlace;
using bn::reader::BookViewer;
using bn::test::BookBlock;
using bn::test::BookChapter;
using bn::test::BookParagraph;
using bn::test::BookStyle;
using bn::test::BookText;
using bn::test::ImageFace;
using bn::test::viewer::ChooseSleepScreen;
using bn::test::viewer::Fixture;
using bn::test::viewer::ImageWithDigits;
using bn::test::viewer::kMargin;
using bn::test::viewer::kMono;
using bn::test::viewer::kRegular;
using bn::test::viewer::kSans;
using bn::test::viewer::LongChapter;
using bn::test::viewer::Refused;
using bn::test::viewer::RunOf;
using bn::test::viewer::Short;
using bn::test::viewer::TestFace;
using bn::test::viewer::TestFaces;
using bn::test::viewer::TopOfLine;
using bn::test::viewer::WidthIn;
using State = BookViewer::State;

// The lines above and below a page are in the smaller of the image's two
// sizes, 20, whose lines are 24 pixels high. A line's baseline is 17 pixels
// below its top: the ascent of 16, plus half of the 3 by which a line is
// higher than the ascent and the descent of 5. A letter's picture is 10
// pixels high above the baseline, and the pen advances 10 after a letter
// and 5 after a space. Each line takes its height and a third of it, 32
// pixels, from the page's text.
constexpr int kLineRoom = 32;
// The top of the pictures of the line above the page, and of the line below.
constexpr int kHeadTop = kMargin + 17 - 10;
constexpr int kFootTop = 400 - kMargin - 24 + 17 - 10;

// A battery whose voltage reads as 55% left.
constexpr bn::core::BatteryModel kBatteryModel = {
    .capacityMah = 1000,
    .millivoltsAtTenths = {4000, 4010, 4020, 4030, 4040, 4050, 4060, 4070, 4080, 4090, 4100},
};
bn::reader::BatteryLevel HalfFull() {
  bn::reader::BatteryLevel level(&kBatteryModel);
  level.Update({.countedOutMah = 0, .millivolts = 4055, .external = false, .chargeDone = false});
  return level;
}

TEST(BookViewer, ShowsTheBooksTitleAboveThePageAndTheChaptersTitleAndTheBatteryBelowIt) {
  Fixture fixture;
  fixture.pageLines = true;
  fixture.image = ImageWithDigits();
  const bn::reader::BatteryLevel battery = HalfFull();
  fixture.battery = &battery;
  fixture.Book("book", {Short(12)}, 700, {}, {},
               {.title = "a book", .contents = {{.depth = 0, .document = 0, .id = "", .label = "one"}}});
  fixture.Start();
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->LineRoom(), kLineRoom);
  // The title is 53 pixels wide, centered on the panel's 240.
  EXPECT_EQ(fixture.LeftsAt(kHeadTop), (std::vector<int>{93, 108, 118, 128, 138}));
  // The page's text begins below the line above it, and has room for 8 lines
  // of 36 in the 288 pixels that the margins and the two lines leave.
  EXPECT_EQ(fixture.LeftsAt(TopOfLine(0) + kLineRoom), (std::vector<int>{24, 39}));
  EXPECT_EQ(fixture.viewer->Lines().size(), 8U);
  // Below the page: the battery's 55%, 28 pixels wide, against the right
  // margin, and the chapter's title, 28 wide, centered in the 88 pixels
  // around the panel's middle that come no nearer the battery than a line's
  // height.
  EXPECT_EQ(fixture.LeftsAt(kFootTop), (std::vector<int>{188, 198, 208, 106, 116, 126}));
  // Nothing of the page's text reaches the lines.
  for (const BookViewer::Placed& placed : fixture.viewer->Glyphs()) {
    if (placed.y != kHeadTop && placed.y != kFootTop) {
      EXPECT_GE(placed.y, kMargin + kLineRoom);
      EXPECT_LE(placed.y + placed.height, 400 - kMargin - kLineRoom);
    }
  }
}

TEST(BookViewer, LeavesOutWhatItHasNoTitleOrLevelFor) {
  // A book with no title and no contents, and a battery with no level.
  Fixture fixture;
  fixture.pageLines = true;
  fixture.image = ImageWithDigits();
  const bn::reader::BatteryLevel battery(&kBatteryModel);
  fixture.battery = &battery;
  fixture.Book("book", {Short(12)});
  fixture.Start();
  fixture.Settle();
  EXPECT_TRUE(fixture.LeftsAt(kHeadTop).empty());
  EXPECT_TRUE(fixture.LeftsAt(kFootTop).empty());
  // The page still leaves room for the lines.
  EXPECT_EQ(fixture.LeftsAt(TopOfLine(0) + kLineRoom), (std::vector<int>{24, 39}));
}

TEST(BookViewer, WritesTheLinesInTheTypefaceTheReaderChoseWhateverTheBooksBodyIsIn) {
  for (const bn::epub::CssFamilyClass body : {bn::epub::CssFamilyClass::kSerif, bn::epub::CssFamilyClass::kSans}) {
    Fixture fixture;
    fixture.pageLines = true;
    fixture.image = ImageWithDigits();
    BookBlock block;
    block.pieces = {BookStyle(RunOf(0, body)), BookText("xx xx")};
    fixture.Book("book", {{.imported = true, .blocks = {block}}}, 700, {}, {},
                 {.title = "a book", .contents = {{.depth = 0, .document = 0, .id = "", .label = "one"}}});
    fixture.Start();
    fixture.Settle();
    // The reader reads in the serif, whose letters are a pixel shorter than the
    // sans's. Text in the sans would have its tops a pixel higher.
    EXPECT_EQ(fixture.LeftsAt(kHeadTop).size(), 5U) << int{std::to_underlying(body)};
    EXPECT_TRUE(fixture.LeftsAt(kHeadTop - 1).empty()) << int{std::to_underlying(body)};
    EXPECT_FALSE(fixture.LeftsAt(kFootTop).empty()) << int{std::to_underlying(body)};
  }
}

TEST(BookViewer, TitlesAPageWithTheLastEntryOfItsChapterPlacedAtOrBeforeIt) {
  // Three entries in the first chapter: one at its start, and two at an id in
  // its thirteenth paragraph, the second nested in the first. The second
  // chapter has none. Each title has its own length, so the number of glyphs
  // below the page tells which it is.
  Fixture fixture;
  fixture.pageLines = true;
  fixture.image = ImageWithDigits();
  BookChapter first = Short(24);
  first.blocks[12].pieces.insert(first.blocks[12].pieces.begin(), bn::test::BookAnchor("part"));
  fixture.Book("book", {first, Short(12)}, 700, {}, {},
               {.title = "",
                .contents = {{.depth = 0, .document = 0, .id = "", .label = "ab"},
                             {.depth = 0, .document = 0, .id = "part", .label = "abcd"},
                             {.depth = 1, .document = 0, .id = "part", .label = "abcdef"}}});
  fixture.Start();
  fixture.Settle();
  // Pages of eight paragraphs: the second page holds the id, and is still
  // the first entry's; the third begins after it.
  const std::vector<std::pair<std::uint32_t, std::size_t>> wanted = {{0, 2}, {8, 2}, {16, 6}};
  for (const auto& [block, glyphs] : wanted) {
    EXPECT_EQ(fixture.viewer->First().block, block);
    EXPECT_EQ(fixture.LeftsAt(kFootTop).size(), glyphs) << block;
    fixture.Go(Button::kDown);
  }
  // The second chapter has no entry of its own: its pages are the first
  // chapter's last entry's.
  EXPECT_EQ(fixture.viewer->Chapter(), 1U);
  EXPECT_EQ(fixture.LeftsAt(kFootTop).size(), 6U);
}

TEST(BookViewer, PlacesAnEntryWhoseIdItCannotFindAtItsChaptersStart) {
  Fixture fixture;
  fixture.pageLines = true;
  fixture.image = ImageWithDigits();
  fixture.Book("book", {Short(24)}, 700, {}, {},
               {.title = "", .contents = {{.depth = 0, .document = 0, .id = "nowhere", .label = "abc"}}});
  fixture.Start();
  fixture.Settle();
  EXPECT_EQ(fixture.LeftsAt(kFootTop).size(), 3U);
}

TEST(BookViewer, TitlesEachPageOfAChapterWithMoreEntriesThanItKeeps) {
  // Forty entries in one chapter, one at an id at the start of each of its
  // forty paragraphs: more than the viewer keeps at once. Their labels are one
  // to seven letters long in turn, so the number of glyphs below a page tells
  // which entry titles it. The contents list the entries in the chapter's
  // order, and then in the reverse order.
  constexpr std::size_t kEntries = 40;
  static_assert(kEntries > bn::reader::ChapterTitles::kEntriesBefore + bn::reader::ChapterTitles::kEntriesAfter);
  const auto letters = [](std::size_t entry) { return 1 + (entry % 7); };
  for (const bool reversed : {false, true}) {
    Fixture fixture;
    fixture.pageLines = true;
    fixture.image = ImageWithDigits();
    BookChapter chapter = Short(kEntries);
    std::vector<bn::test::BookContentsEntry> contents;
    for (std::size_t i = 0; i < kEntries; ++i) {
      const std::string id = "p" + std::to_string(i);
      chapter.blocks[i].pieces.insert(chapter.blocks[i].pieces.begin(), bn::test::BookAnchor(id));
      contents.push_back({.depth = 0, .document = 0, .id = id, .label = std::string("abcdefg", letters(i))});
    }
    if (reversed) {
      std::ranges::reverse(contents);
    }
    fixture.Book("book", {chapter}, 700, {}, {}, {.title = "", .contents = contents});
    fixture.Start();
    fixture.Settle();
    // Pages of eight paragraphs, each titled by the entry at its first: down
    // to the chapter's last page, and back up to its first.
    const std::vector<std::uint32_t> firsts = {0, 8, 16, 24, 32, 24, 16, 8, 0};
    for (std::size_t page = 0; page < firsts.size(); ++page) {
      if (page != 0) {
        fixture.Go(page < 5 ? Button::kDown : Button::kUp);
      }
      const std::uint32_t block = firsts[page];
      EXPECT_EQ(fixture.viewer->First().block, block) << (reversed ? "reversed, " : "") << "page " << page;
      EXPECT_EQ(fixture.LeftsAt(kFootTop).size(), letters(block)) << (reversed ? "reversed, " : "") << "page " << page;
    }
  }
}

TEST(BookViewer, LetsAnEntryPlacedAtTheChaptersStartTitleItBeforeOneItCouldNotPlace) {
  // At the chapter's start, an entry with no id, which is placed there,
  // titles the page before an entry whose id the chapter does not have,
  // though that one comes later in the contents. Of two entries whose ids the
  // chapter does not have, the first in the contents titles the page.
  const std::vector<std::pair<std::vector<bn::test::BookContentsEntry>, std::size_t>> cases = {
      {{{.depth = 0, .document = 0, .id = "", .label = "ab"},
        {.depth = 1, .document = 0, .id = "nowhere", .label = "abcd"}},
       2},
      {{{.depth = 0, .document = 0, .id = "gone", .label = "abc"},
        {.depth = 0, .document = 0, .id = "lost", .label = "abcdef"}},
       3},
  };
  for (const auto& [contents, glyphs] : cases) {
    Fixture fixture;
    fixture.pageLines = true;
    fixture.image = ImageWithDigits();
    fixture.Book("book", {Short(24)}, 700, {}, {}, {.title = "", .contents = contents});
    fixture.Start();
    fixture.Settle();
    EXPECT_EQ(fixture.LeftsAt(kFootTop).size(), glyphs) << contents.front().label;
  }
}

// Where the glyphs of a page's number begin, at the left of the line below
// the page: "2/3" is three glyphs, 10 pixels apart.
const std::vector<int> kThreeAtLeft = {kMargin, kMargin + 10, kMargin + 20};

TEST(BookViewer, NumbersEachPageOfAChapterOnceItHasCountedThePages) {
  // Chapters of three pages and two, of eight paragraphs a page, with no title
  // and no contents, so that the line below a page holds only its number. The
  // viewer draws the page after ahead into the list, so the test reads the
  // list once a page is shown, before the viewer draws ahead. A glyph's
  // picture tells which character it is.
  Fixture fixture;
  fixture.pageLines = true;
  fixture.drawAhead = true;
  fixture.image = ImageWithDigits();
  fixture.Book("book", {Short(24), Short(12)});
  fixture.Start();
  fixture.TickUntilShown();
  // The viewer counts the chapter's pages after it shows the first, which has
  // no number until then.
  EXPECT_TRUE(fixture.LeftsAt(kFootTop).empty());
  // Once it has counted them, it shows that page again with its number, as a
  // page turned: "1/3".
  fixture.TickUntilShown();
  EXPECT_EQ(fixture.LinesThatBegin("book: chapter 1: 3 pages, counted in").size(), 1U);
  EXPECT_TRUE(fixture.Said("book: chapter 1: the page shown again, with its number"));
  EXPECT_EQ(fixture.viewer->First().block, 0U);
  EXPECT_EQ(fixture.Refreshes(), (std::vector<RefreshMode>{RefreshMode::kFull, RefreshMode::kFast}));
  EXPECT_EQ(fixture.LeftsAt(kFootTop), kThreeAtLeft);
  const std::vector<std::uint32_t> first = fixture.PicturesAt(kFootTop);
  ASSERT_EQ(first.size(), 3U);
  fixture.Settle();
  // It drew the second page ahead before it had counted the pages, and drew it
  // again with its number once it had: "2/3".
  fixture.Press(Button::kDown);
  fixture.TickUntilShown();
  EXPECT_EQ(fixture.viewer->First().block, 8U);
  EXPECT_EQ(fixture.LeftsAt(kFootTop), kThreeAtLeft);
  const std::vector<std::uint32_t> second = fixture.PicturesAt(kFootTop);
  ASSERT_EQ(second.size(), 3U);
  EXPECT_NE(second[0], second[2]);
  EXPECT_NE(second[0], first[0]);
  EXPECT_EQ(second[1], first[1]);
  EXPECT_EQ(second[2], first[2]);
  // "3/3".
  fixture.Settle();
  fixture.Press(Button::kDown);
  fixture.TickUntilShown();
  EXPECT_EQ(fixture.viewer->First().block, 16U);
  EXPECT_EQ(fixture.PicturesAt(kFootTop), (std::vector<std::uint32_t>{second[2], second[1], second[2]}));
  fixture.Settle();
  fixture.Press(Button::kUp);
  fixture.TickUntilShown();
  EXPECT_EQ(fixture.PicturesAt(kFootTop), second);
  // A page that was shown once the count was done keeps its number: the viewer
  // does not show it again.
  fixture.Settle();
  EXPECT_EQ(fixture.LinesThatBegin("book: chapter 1: the page shown again").size(), 1U);
  // The next chapter: the viewer counts it once its first page is shown, and
  // then shows that page again with its number, "1/2".
  fixture.Press(Button::kRight);
  fixture.TickUntilShown();
  EXPECT_EQ(fixture.viewer->Chapter(), 1U);
  EXPECT_TRUE(fixture.LeftsAt(kFootTop).empty());
  fixture.TickUntilShown();
  EXPECT_EQ(fixture.LinesThatBegin("book: chapter 2: 2 pages, counted in").size(), 1U);
  EXPECT_EQ(fixture.PicturesAt(kFootTop), (std::vector<std::uint32_t>{first[0], second[1], second[0]}));
  // "2/2".
  fixture.Settle();
  fixture.Press(Button::kDown);
  fixture.TickUntilShown();
  EXPECT_EQ(fixture.PicturesAt(kFootTop), (std::vector<std::uint32_t>{second[0], second[1], second[0]}));
  // The viewer counts the pages of a chapter once while it is shown.
  fixture.Settle();
  EXPECT_EQ(fixture.LinesThatBegin("book: chapter 2: 2 pages").size(), 1U);
  EXPECT_EQ(fixture.LinesThatBegin("book: chapter 2: the page shown again").size(), 1U);
}

TEST(BookViewer, NumbersAPageThatBeginsInsideACountedPageAsThePageThatHoldsItsFirstLine) {
  // A chapter of 20 paragraphs, counted as pages from paragraphs 0, 8 and 16,
  // read as the test above reads it.
  Fixture fixture;
  fixture.pageLines = true;
  fixture.drawAhead = true;
  fixture.image = ImageWithDigits();
  fixture.Book("book", {Short(20), Short(12)});
  fixture.Start();
  fixture.Settle();
  // "2/3".
  fixture.Press(Button::kDown);
  fixture.TickUntilShown();
  const std::vector<std::uint32_t> second = fixture.PicturesAt(kFootTop);
  ASSERT_EQ(second.size(), 3U);
  // Up from the next chapter's first page fills the chapter's last page up
  // from its end, from paragraph 12, and the page before it from paragraph 4.
  // The viewer keeps the count of the chapter shown, so the first of these
  // has no number: the viewer counts the chapter again once it is shown.
  fixture.Settle();
  fixture.Go(Button::kRight);
  fixture.Press(Button::kUp);
  fixture.TickUntilShown();
  EXPECT_EQ(fixture.viewer->Chapter(), 0U);
  EXPECT_EQ(fixture.viewer->First().block, 12U);
  EXPECT_TRUE(fixture.LeftsAt(kFootTop).empty());
  fixture.Settle();
  fixture.Press(Button::kUp);
  fixture.TickUntilShown();
  EXPECT_EQ(fixture.viewer->First().block, 4U);
  // Paragraph 4 is on the first page counted: "1/3".
  const std::vector<std::uint32_t> first = fixture.PicturesAt(kFootTop);
  ASSERT_EQ(first.size(), 3U);
  EXPECT_NE(first[0], second[0]);
  EXPECT_NE(first[0], second[2]);
  EXPECT_EQ(first[1], second[1]);
  EXPECT_EQ(first[2], second[2]);
  // Paragraph 12 is on the second: "2/3".
  fixture.Settle();
  fixture.Press(Button::kDown);
  fixture.TickUntilShown();
  EXPECT_EQ(fixture.viewer->First().block, 12U);
  EXPECT_EQ(fixture.PicturesAt(kFootTop), second);
}

// The serif, the sans and the monospace face in four styles each, at 20 and 30,
// and the fallback at each size: 26 faces.
std::vector<std::uint8_t> ImageOfManyFaces() {
  std::vector<ImageFace> faces = TestFaces();
  for (const std::uint16_t size : {std::uint16_t{20}, std::uint16_t{30}}) {
    for (std::uint8_t style = 1; style < 4; ++style) {
      faces.push_back(TestFace(kSans, style, size));
      faces.push_back(TestFace(kMono, style, size));
    }
  }
  return bn::test::FontImageBytes(faces);
}

// A chapter of six pages in more faces than the image holds at once, each page
// after a page break: plain, then the serif's four styles at 30, the sans's, the
// monospace face's, and the serif's and the monospace face's four at 20. In a
// book with a chapter that has not been imported, the sans's text is in the
// serif, and the other faces are still too many.
BookChapter ChapterInManyFaces() {
  const auto styled = [](bn::epub::CssFamilyClass family, std::uint16_t size) {
    BookBlock block;
    block.style.has = bn::epub::kBlockBreaking;
    block.style.breaking = bn::epub::kBreakPageBefore;
    if (size != 0) {
      block.style.has |= bn::epub::kBlockSize;
      block.style.size = size;
    }
    for (std::uint16_t bits = 0; bits < 4; ++bits) {
      block.pieces.push_back(BookStyle(RunOf(bits, family)));
      block.pieces.push_back(BookText("x "));
    }
    return block;
  };
  return {.imported = true,
          .blocks = {BookParagraph("xx"), styled(bn::epub::CssFamilyClass::kUnset, 0),
                     styled(bn::epub::CssFamilyClass::kSans, 0), styled(bn::epub::CssFamilyClass::kMono, 0),
                     styled(bn::epub::CssFamilyClass::kUnset, 667), styled(bn::epub::CssFamilyClass::kMono, 667)}};
}

TEST(BookViewer, GivesUpCountingAChaptersPagesWhereTheImageCannotHoldAllItsFaces) {
  // Down begins each page with at most eight faces held, so it holds every
  // face that a page uses.
  Fixture down;
  down.image = ImageOfManyFaces();
  down.Book("book", {ChapterInManyFaces()});
  down.Start();
  down.Settle();
  for (int page = 0; page < 5; ++page) {
    down.Go(Button::kDown);
  }
  EXPECT_EQ(down.Where(), "chapter 1 at 5+0");
  EXPECT_EQ(down.viewer->Setting().RunsNotHeld(), 0U);

  // The count holds every face that the chapter uses, more than the image
  // holds at once (draw::FontImage::kMostHeld), so it lays some text out in
  // another face than Down does: the viewer gives it up.
  Fixture fixture;
  fixture.pageLines = true;
  fixture.drawAhead = true;
  fixture.image = ImageOfManyFaces();
  fixture.Book("book", {ChapterInManyFaces()});
  fixture.Start();
  fixture.Settle();
  EXPECT_TRUE(fixture.Said(
      "book: chapter 1: its pages are not counted, since the fonts image could not hold all of its faces at once"))
      << fixture.AllLines();
  EXPECT_TRUE(fixture.LinesThatBegin("book: chapter 1: 6 pages").empty()) << fixture.AllLines();
  EXPECT_FALSE(fixture.viewer->Counting());
}

// Whether the viewer gave up counting a chapter, which leaves the image holding
// every face it can.
bool ImageIsFull(const Fixture& fixture) {
  return fixture.Said("since the fonts image could not hold all of its faces at once");
}

// Where each glyph on the panel from row `top` down is, and its size, which
// tells the faces of the test images apart.
std::vector<std::array<std::int32_t, 4>> PlacedFrom(const Fixture& fixture, std::int32_t top) {
  std::vector<std::array<std::int32_t, 4>> glyphs;
  for (const BookViewer::Placed& placed : fixture.viewer->Glyphs()) {
    if (placed.y >= top) {
      glyphs.push_back({placed.x, placed.y, placed.width, placed.height});
    }
  }
  return glyphs;
}

TEST(BookViewer, DrawsEachScreenInThePagesPlaceInItsOwnFacesWhereThePageLeftTheImageNoRoom) {
  // The screens that take the page's place, each drawn once a book's first
  // chapter has been counted: the menu, the note of a second chapter that was
  // refused, the note that a second chapter is being prepared, and the plain
  // page and the cover for sleep.
  enum class Screen : std::uint8_t { kMenu, kNote, kImportNote, kPlainSleep, kCover };
  const auto drawn = [](const BookChapter& first, Screen screen, bool full) {
    Fixture fixture;
    fixture.pageLines = true;
    fixture.drawAhead = true;
    fixture.image = ImageOfManyFaces();
    switch (screen) {
      case Screen::kMenu:
      case Screen::kNote:
      case Screen::kPlainSleep:
        fixture.Book("book", {first, Refused(bn::epub::ImportReason::kNoMemory)});
        break;
      case Screen::kImportNote:
        fixture.storage.Put(Fixture::EpubOf("book"), bn::test::Epub(bn::test::BookOfChapters(2, 5)));
        fixture.Book("book", {first, {.imported = false, .blocks = {}}});
        break;
      case Screen::kCover:
        EXPECT_TRUE(bn::test::PutPictureBook(
            fixture.storage, Fixture::EpubOf("book"), Fixture::BundleOf("book"),
            {{.name = "OEBPS/cover.png", .bytes = bn::test::viewer::LevelsPng(80, 40), .cover = true}}, {first}));
        break;
    }
    ChooseSleepScreen(fixture,
                      screen == Screen::kCover ? bn::reader::SleepScreen::kCover : bn::reader::SleepScreen::kPlain);
    fixture.Start();
    fixture.Settle();
    EXPECT_EQ(ImageIsFull(fixture), full);
    switch (screen) {
      case Screen::kMenu:
        fixture.Go(Button::kConfirm);
        EXPECT_TRUE(fixture.viewer->MenuOpen());
        break;
      case Screen::kNote:
        fixture.Go(Button::kRight);
        EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kRefused);
        break;
      case Screen::kImportNote:
        // Each reading of the clock advances it a tenth of a second, so the
        // import soon takes longer than the viewer waits with its note.
        fixture.clock.step = 100'000;
        fixture.Press(Button::kRight);
        for (int turn = 0; turn < 1000 && fixture.viewer->ImportTitle().empty(); ++turn) {
          fixture.display.busy = false;
          fixture.viewer->Tick();
        }
        EXPECT_EQ(fixture.viewer->ImportTitle(), "Preparing chapter 2 of 2") << fixture.AllLines();
        break;
      case Screen::kPlainSleep:
      case Screen::kCover:
        fixture.viewer->Sleep();
        fixture.Settle();
        EXPECT_TRUE(fixture.Said(screen == Screen::kCover ? "book: asleep, the screen shows the cover"
                                                          : "book: asleep, the screen shows a plain page"))
            << fixture.AllLines();
        break;
    }
    return PlacedFrom(fixture, 0);
  };
  const BookChapter plain = {.imported = true, .blocks = {BookParagraph("xx")}};
  for (const Screen screen : {Screen::kMenu, Screen::kNote, Screen::kImportNote, Screen::kPlainSleep, Screen::kCover}) {
    const auto roomy = drawn(plain, screen, false);
    EXPECT_FALSE(roomy.empty());
    EXPECT_TRUE(drawn(ChapterInManyFaces(), screen, true) == roomy) << int{std::to_underlying(screen)};
  }
}

TEST(BookViewer, DrawsTheBandInItsOwnFaceOverAPageThatLeftTheImageNoRoom) {
  // The band over the last page of a book, which has no page after it to draw
  // ahead, so that the list holds the page shown.
  const auto drawn = [](const BookChapter& chapter, int pages, bool full) {
    Fixture fixture;
    fixture.pageLines = true;
    fixture.drawAhead = true;
    fixture.image = ImageOfManyFaces();
    fixture.Book("book", {chapter});
    ChooseSleepScreen(fixture, bn::reader::SleepScreen::kBand);
    fixture.Start();
    fixture.Settle();
    for (int page = 1; page < pages; ++page) {
      fixture.Go(Button::kDown);
    }
    fixture.viewer->Sleep();
    fixture.Settle();
    // Waking is a fresh start, at the page shown. The viewer draws that page,
    // and then counts the chapter, which is what fills the image.
    fixture.StartAgain();
    EXPECT_EQ(fixture.Where(), "chapter 1 at " + std::to_string(pages - 1) + "+0");
    EXPECT_EQ(ImageIsFull(fixture), full);
    const auto page = PlacedFrom(fixture, 0);
    fixture.viewer->Sleep();
    fixture.Settle();
    EXPECT_TRUE(fixture.Said("book: asleep, the screen shows a band over the page")) << fixture.AllLines();
    // The page's text, in the upper half of the panel, stays as it was.
    const auto asleep = PlacedFrom(fixture, 0);
    const auto above = [](const std::array<std::int32_t, 4>& glyph) { return glyph[1] < 200; };
    EXPECT_GT(std::ranges::count_if(page, above), 0);
    EXPECT_TRUE(std::ranges::equal(page | std::views::filter(above), asleep | std::views::filter(above)));
    return PlacedFrom(fixture, 200);
  };
  const auto roomy = drawn({.imported = true, .blocks = {BookParagraph("xx")}}, 1, false);
  EXPECT_FALSE(roomy.empty());
  EXPECT_TRUE(drawn(ChapterInManyFaces(), 6, true) == roomy);
}

TEST(BookViewer, IsNotIdleWhileItCountsTheChaptersPages) {
  Fixture fixture;
  fixture.pageLines = true;
  fixture.drawAhead = true;
  // Five pages of eight paragraphs.
  fixture.Book("book", {Short(40)});
  fixture.Start();
  fixture.TickUntilShown();
  for (int turn = 0; turn < 200000 && !fixture.viewer->Counting(); ++turn) {
    fixture.display.busy = false;
    fixture.viewer->Tick();
  }
  ASSERT_TRUE(fixture.viewer->Counting()) << fixture.AllLines();
  // Once the page's place is saved, the count still keeps the device awake.
  // The viewer counts at most a page a turn.
  fixture.clock.now += BookViewer::kSaveAfterUs + 1000;
  fixture.display.busy = false;
  fixture.viewer->Tick();
  ASSERT_EQ(fixture.viewer->PlacesSaved(), 1U);
  ASSERT_TRUE(fixture.viewer->Counting()) << fixture.AllLines();
  EXPECT_FALSE(fixture.viewer->Idle());
  // Once the count is over, it is idle.
  fixture.Settle();
  EXPECT_EQ(fixture.LinesThatBegin("book: chapter 1: 5 pages, counted in").size(), 1U) << fixture.AllLines();
  EXPECT_FALSE(fixture.viewer->Counting());
  EXPECT_TRUE(fixture.viewer->Idle());
}

TEST(BookViewer, CutsATitleTooLongForItsLineShortWithAnEllipsis) {
  // A title of 24 letters and two spaces reaches 248 pixels, more than the
  // 192 between the margins. Its first 17 letters, with the two spaces
  // between them, put the ellipsis 180 pixels in, and it reaches 190: one
  // letter more would reach 200. The 190 are centered in the 192. A title of
  // 170 bytes, more than the line reads, that begins the same way is cut at
  // the same place. The book's title above the page and the chapter's title
  // below it, which has the same room, are each cut so.
  std::string longer = "abcdefgh";
  while (longer.size() < 170) {
    longer += " abcdefgh";
  }
  static_assert(bn::reader::MenuDrawer::kMostLineBytes < 170);
  for (const std::string& title : {std::string("abcdefgh abcdefgh abcdefgh"), longer}) {
    Fixture fixture;
    fixture.pageLines = true;
    fixture.image = ImageWithDigits();
    fixture.Book("book", {Short(1)}, 700, {}, {},
                 {.title = title, .contents = {{.depth = 0, .document = 0, .id = "", .label = title}}});
    fixture.Start();
    fixture.Settle();
    for (const int top : {kHeadTop, kFootTop}) {
      const std::vector<int> lefts = fixture.LeftsAt(top);
      ASSERT_EQ(lefts.size(), 18U) << title.size() << " bytes, at " << top;
      EXPECT_EQ(lefts.front(), kMargin + 1);
      EXPECT_EQ(lefts[8], kMargin + 86);
      EXPECT_EQ(lefts.back(), kMargin + 181);
      std::size_t ellipses = 0;
      for (const BookViewer::Placed& placed : fixture.viewer->Glyphs()) {
        if (placed.y == top && placed.width == WidthIn(kRegular, 20) + 2) {
          EXPECT_EQ(placed.x, kMargin + 181);
          ++ellipses;
        }
      }
      EXPECT_EQ(ellipses, 1U) << title.size() << " bytes, at " << top;
    }
  }
}

TEST(BookViewer, ReportsOnlyTheTimesOfShowingThePageAgainWithItsNumber) {
  Fixture fixture;
  fixture.pageLines = true;
  fixture.drawAhead = true;
  fixture.image = ImageWithDigits();
  fixture.Book("book", {Short(24)});
  // Opening, laying out and drawing the page each take at least 30 ms the first
  // time, and no time the second.
  fixture.clock.step = 30000;
  fixture.Start();
  for (int turn = 0; turn < 200000 && !fixture.Said("book: chapter 1: the page shown again"); ++turn) {
    fixture.display.busy = false;
    fixture.viewer->Tick();
  }
  ASSERT_TRUE(fixture.Said("book: chapter 1: the page shown again, with its number")) << fixture.AllLines();
  fixture.clock.step = 0;
  fixture.TickUntilShown();
  const std::vector<std::string> pages = fixture.LinesThatBegin("book: chapter 1 at 0+0, ");
  ASSERT_EQ(pages.size(), 2U) << fixture.AllLines();
  EXPECT_EQ(pages[0].find(" 0 ms"), std::string::npos) << pages[0];
  EXPECT_TRUE(pages[1].ends_with(": opened 0 ms, paged 0 ms, drawn 0 ms")) << pages[1];
}

TEST(BookViewer, KeepsThePageShownWithoutItsNumberWhenTheCardFailsToReadItAgain) {
  // Long chapters, so that laying the first page out again, after the count
  // read the chapter to its end, reads the card.
  Fixture fixture;
  fixture.pageLines = true;
  fixture.drawAhead = true;
  fixture.image = ImageWithDigits();
  fixture.Book("book", {LongChapter(), LongChapter()});
  fixture.Start();
  fixture.TickUntilShown();
  EXPECT_TRUE(fixture.LeftsAt(kFootTop).empty());
  // The card fails every read once the count is done, as the viewer begins
  // laying out the page shown again.
  for (int turn = 0; turn < 200000 && !fixture.Said("book: chapter 1: the page shown again"); ++turn) {
    fixture.display.busy = false;
    fixture.viewer->Tick();
  }
  ASSERT_TRUE(fixture.Said("book: chapter 1: the page shown again, with its number")) << fixture.AllLines();
  fixture.storage.failReads = true;
  fixture.Settle();
  EXPECT_TRUE(fixture.Said("book: the viewer could not read the card: the page shown stays, without its number"))
      << fixture.AllLines();
  EXPECT_EQ(fixture.viewer->CurrentState(), State::kReady);
  EXPECT_EQ(fixture.viewer->Shown(), 1U);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
  // The page after, once the card reads again, has its number.
  fixture.storage.failReads = false;
  fixture.Settle();
  fixture.Press(Button::kDown);
  fixture.TickUntilShown();
  EXPECT_NE(fixture.viewer->First(), ChapterPlace{});
  EXPECT_FALSE(fixture.LeftsAt(kFootTop).empty());
}

}  // namespace
