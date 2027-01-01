#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <ranges>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "books/chapter_titles.h"
#include "bundle_builder.h"
#include "core/power.h"
#include "draw/font.h"
#include "epub/css.h"
#include "epub/import_reason.h"
#include "epub/segment.h"
#include "font_image.h"
#include "picture_books.h"
#include "reader/book_viewer.h"
#include "settings/battery_level.h"
#include "settings/reader_settings.h"
#include "storage_fakes.h"
#include "test_books.h"
#include "ui/menu_drawer.h"
#include "viewer_fixture.h"

// The lines that the viewer draws above and below a page: the titles, the
// battery's level, the page number, and the percentage.

namespace {

using bn::core::Button;
using bn::core::RefreshMode;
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
using bn::test::viewer::Refused;
using bn::test::viewer::RunOf;
using bn::test::viewer::Short;
using bn::test::viewer::TestFace;
using bn::test::viewer::TestFaces;
using bn::test::viewer::TopOfLine;
using bn::test::viewer::WidthIn;

// The lines above and below a page use the smaller of the image's two sizes,
// 20, whose lines are 24 pixels high. A line's baseline is 17 pixels below its
// top: the ascent of 16, plus half of the 3 pixels by which the line is higher
// than the ascent and the descent of 5. A letter's bitmap ends at the baseline
// and is 10 pixels high. The pen advances by 10 after a letter and by 5 after a
// space. Each of the two lines reduces the height of the page's text by 32
// pixels, its own height and a third of it.
constexpr int kChromeRoom = 32;
// The top of the bitmaps in the line above the page, and in the line below it.
constexpr int kHeadTop = kMargin + 17 - 10;
constexpr int kFootTop = 400 - kMargin - 24 + 17 - 10;

// A battery whose voltage reads as 55% left.
constexpr bn::core::BatteryModel kBatteryModel = {
    .capacityMah = 1000,
    .millivoltsAtTenths = {4000, 4010, 4020, 4030, 4040, 4050, 4060, 4070, 4080, 4090, 4100},
};
bn::reader::BatteryLevel HalfFull() {
  bn::reader::BatteryLevel level(&kBatteryModel);
  level.Update({.countedOutMah = 0, .millivolts = 4055, .charging = false, .chargeDone = false});
  return level;
}

// Returns the digits, the percent sign, and the tilde that the test panel shows
// at its right margin, in the line whose bitmaps begin at row `top`. It reads
// them from the placed glyphs, so it also covers a page that the viewer drew
// ahead.
std::string RightLabel(const Fixture& fixture, int top) {
  bn::draw::FontImage fonts;
  EXPECT_EQ(fonts.Open(fixture.image), bn::draw::FontStatus::kOk);
  std::string label;
  for (const auto& placed : fixture.viewer->Glyphs()) {
    if (placed.y != top || placed.x < 160) {
      continue;
    }
    for (const char letter : std::string_view("0123456789~%")) {
      bn::draw::Glyph glyph;
      if (fonts.FaceAt(0).Find(static_cast<std::uint32_t>(letter), glyph) && glyph.pictureAt == placed.picture) {
        label += letter;
        break;
      }
    }
  }
  return label;
}

TEST(BookViewer, ShowsBatteryAboveBookProgressAndCentersBothTitles) {
  Fixture fixture;
  fixture.pageChrome = true;
  fixture.image = ImageWithDigits();
  const bn::reader::BatteryLevel battery = HalfFull();
  fixture.battery = &battery;
  fixture.Book("book", {Short(12)}, 700, {}, {},
               {.title = "a book", .contents = {{.depth = 0, .document = 0, .id = "", .label = "one"}}});
  fixture.Start();
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->PageChromeRoom(), kChromeRoom);
  // The title is 53 pixels wide, and centered on the panel's 240.
  EXPECT_EQ(fixture.LeftsAt(kHeadTop), (std::vector<int>{188, 198, 208, 93, 108, 118, 128, 138}));
  EXPECT_EQ(RightLabel(fixture, kHeadTop), "55%");
  EXPECT_EQ(RightLabel(fixture, kFootTop), "66%");
  // The page's text begins below the line above it. The margins and the two
  // lines leave 288 pixels, room for 8 text lines of 36.
  EXPECT_EQ(fixture.LeftsAt(TopOfLine(0) + kChromeRoom), (std::vector<int>{24, 39}));
  EXPECT_EQ(fixture.viewer->Lines().size(), 8U);
  // Below the page, the percentage, 28 pixels wide, ends at the right margin.
  // The chapter's title, also 28 wide, is centered on the panel. It may use the
  // 88 pixels around the middle that keep a line's height away from the
  // percentage.
  EXPECT_EQ(fixture.LeftsAt(kFootTop), (std::vector<int>{188, 198, 208, 106, 116, 126}));
  // The page's text does not reach the two lines.
  for (const BookViewer::Placed& placed : fixture.viewer->Glyphs()) {
    if (placed.y != kHeadTop && placed.y != kFootTop) {
      EXPECT_GE(placed.y, kMargin + kChromeRoom);
      EXPECT_LE(placed.y + placed.height, 400 - kMargin - kChromeRoom);
    }
  }
}

TEST(BookViewer, DisplaysTheEndOfThePageAsAShareOfTheBooksCharacters) {
  Fixture fixture;
  fixture.pageChrome = true;
  fixture.image = ImageWithDigits();
  fixture.Book("book", {Short(12), Short(12)});
  fixture.Start();
  fixture.Settle();
  EXPECT_EQ(RightLabel(fixture, kFootTop), "33%");
  for (const auto* expected : {"50%", "83%", "100%"}) {
    fixture.Go(Button::kDown);
    EXPECT_EQ(RightLabel(fixture, kFootTop), expected);
  }
  fixture.Go(Button::kUp);
  EXPECT_EQ(RightLabel(fixture, kFootTop), "83%");
}

TEST(BookViewer, MarksBookProgressAsEstimatedUntilTheLastForegroundImport) {
  Fixture fixture;
  fixture.pageChrome = true;
  fixture.image = ImageWithDigits();
  fixture.EpubBook("book", "/books/book.epub", 3, 5, {0});
  fixture.Start();
  fixture.Settle();
  EXPECT_EQ(RightLabel(fixture, kFootTop), "~26%");
  for (const auto* expected : {"~33%", "~60%", "~66%", "93%", "100%"}) {
    fixture.Go(Button::kDown);
    EXPECT_EQ(RightLabel(fixture, kFootTop), expected) << fixture.Where();
  }
}

TEST(BookViewer, RefreshesThePreparedPercentageWithoutRefreshingTheDisplayedPageAfterImport) {
  for (const bool giveUp : {false, true}) {
    Fixture fixture;
    fixture.pageChrome = true;
    fixture.image = ImageWithDigits();
    fixture.drawAhead = true;
    fixture.giveUpMemory = giveUp;
    fixture.importAhead = BookViewer::ImportReach::kRestOfBook;
    // Chapter 1 has enough text to keep the same body class throughout.
    fixture.storage.Put("/books/book.epub", bn::test::Epub(bn::test::BookOfChapters(3, 600, "xx xx xx xx")));
    fixture.EpubBook("book", "/books/book.epub", 3, 600, {0});
    fixture.Start();
    fixture.TickUntilShown();
    EXPECT_EQ(RightLabel(fixture, kFootTop), "~0%");
    fixture.Settle();
    fixture.Wait(BookViewer::kImportAheadAfterUs);
    ASSERT_EQ(fixture.viewer->ChaptersImportedAhead(), 2U) << fixture.AllLines();
    EXPECT_EQ(fixture.Refreshes().size(), 1U);
    fixture.Press(Button::kDown);
    fixture.TickUntilShown();
    EXPECT_EQ(RightLabel(fixture, kFootTop), "0%") << fixture.AllLines();
    EXPECT_TRUE(fixture.Said("(drawn ahead in")) << fixture.AllLines();
  }
}

TEST(BookViewer, DropsAPercentageWrittenAheadOnceTheLastChapterIsImported) {
  // The viewer frees the memory of its pages for each import, so Down can show
  // only the page in the controller's spare plane. After the first of the two
  // imports, Down shows that page with its estimate. After the last import, and
  // before the viewer has its memory back, Down must not show it.
  for (const std::size_t imports : {std::size_t{1}, std::size_t{2}}) {
    Fixture fixture;
    fixture.pageChrome = true;
    fixture.image = ImageWithDigits();
    fixture.drawAhead = true;
    fixture.giveUpMemory = true;
    fixture.importAhead = BookViewer::ImportReach::kRestOfBook;
    fixture.storage.Put("/books/book.epub", bn::test::Epub(bn::test::BookOfChapters(3, 600, "xx xx xx xx")));
    fixture.EpubBook("book", "/books/book.epub", 3, 600, {0});
    fixture.Start();
    // The next page is ready before the viewer may begin to import ahead.
    fixture.Settle();
    ASSERT_EQ(fixture.viewer->ChaptersImportedAhead(), 0U) << fixture.AllLines();
    fixture.clock.now += BookViewer::kImportAheadAfterUs;
    for (int turn = 0; turn < 200000 && fixture.viewer->ChaptersImportedAhead() < imports; ++turn) {
      fixture.display.busy = false;
      fixture.switcher->Tick();
    }
    ASSERT_EQ(fixture.viewer->ChaptersImportedAhead(), imports) << fixture.AllLines();
    const std::size_t shown = fixture.viewer->Shown();
    fixture.Press(Button::kDown);
    fixture.TickUntilShown();
    ASSERT_EQ(fixture.viewer->Shown(), shown + 1) << fixture.AllLines();
    const bool estimate = imports == 1;
    EXPECT_EQ(fixture.Said("book: Down shows the page written ahead"), estimate) << fixture.AllLines();
    EXPECT_EQ(RightLabel(fixture, kFootTop), estimate ? "~0%" : "0%") << fixture.AllLines();
  }
}

TEST(BookViewer, CountsTheWholeChapterInThePercentageOfItsLastPage) {
  // The last paragraph ends with thirty spaces, which no line includes.
  Fixture fixture;
  fixture.pageChrome = true;
  fixture.image = ImageWithDigits();
  BookChapter chapter = Short(7);
  chapter.blocks.push_back(BookParagraph("xx" + std::string(30, ' ')));
  fixture.Book("book", {chapter});
  fixture.Start();
  fixture.Settle();
  ASSERT_EQ(fixture.viewer->Lines().size(), 8U);
  EXPECT_LT(fixture.viewer->Lines().back().end, 32U);
  EXPECT_EQ(RightLabel(fixture, kFootTop), "100%");
}

TEST(BookViewer, SleepsWithoutTheBatteryAboveThePageUnderTheBand) {
  // If the viewer has drawn the next page ahead, it draws the page shown again
  // for the band. If not, it draws the band over the glyphs of the page that it
  // still has.
  for (const bool drawAhead : {false, true}) {
    Fixture fixture;
    fixture.pageChrome = true;
    fixture.drawAhead = drawAhead;
    fixture.image = ImageWithDigits();
    const bn::reader::BatteryLevel battery = HalfFull();
    fixture.battery = &battery;
    fixture.Book("book", {Short(30)}, 700, {}, {}, {.title = "a book", .contents = {}});
    ChooseSleepScreen(fixture, bn::reader::SleepScreen::kBand);
    fixture.Start();
    fixture.Settle();
    ASSERT_EQ(RightLabel(fixture, kHeadTop), "55%");
    fixture.viewer->Sleep();
    fixture.Settle();
    ASSERT_EQ(fixture.viewer->CurrentState(), BookViewer::State::kAsleep);
    ASSERT_TRUE(fixture.Said("book: asleep, the screen shows a band over the page")) << fixture.AllLines();
    // Only the book's title remains above the page.
    EXPECT_EQ(fixture.LeftsAt(kHeadTop), (std::vector<int>{93, 108, 118, 128, 138})) << drawAhead;
  }
}

TEST(BookViewer, RoundedCornersMoveThePageNumberWithoutChangingTheTextOrPageBreaks) {
  Fixture fixture;
  fixture.display.size.cornerRadius = 96;
  fixture.pageChrome = true;
  fixture.drawAhead = true;
  fixture.image = ImageWithDigits();
  fixture.Book("book", {Short(24)});
  fixture.Start();
  fixture.Settle();
  fixture.Press(Button::kDown);
  fixture.TickUntilShown();
  // Each page has eight paragraphs, as on a rectangular panel.
  EXPECT_EQ(fixture.viewer->First().block, 8U);
  EXPECT_EQ(fixture.viewer->Lines().size(), 8U);
  EXPECT_EQ(fixture.LeftsAt(TopOfLine(0) + kChromeRoom), (std::vector<int>{24, 39}));
  // In the line below the page, 24 pixels above the bottom edge, the rounded
  // corner requires 33 pixels at each side.
  EXPECT_EQ(fixture.LeftsAt(kFootTop), (std::vector<int>{33, 43, 53, 179, 189, 199}));
}

TEST(BookViewer, LeavesOutWhatItHasNoTitleOrLevelFor) {
  // The book has no title and no contents, and the battery has no level.
  Fixture fixture;
  fixture.pageChrome = true;
  fixture.image = ImageWithDigits();
  const bn::reader::BatteryLevel battery(&kBatteryModel);
  fixture.battery = &battery;
  fixture.Book("book", {Short(12)});
  fixture.Start();
  fixture.Settle();
  EXPECT_TRUE(fixture.LeftsAt(kHeadTop).empty());
  EXPECT_EQ(RightLabel(fixture, kFootTop), "66%");
  // The page still leaves room for the two lines.
  EXPECT_EQ(fixture.LeftsAt(TopOfLine(0) + kChromeRoom), (std::vector<int>{24, 39}));
}

TEST(BookViewer, WritesThePageChromeInTheTypefaceTheReaderChoseWhateverTheBooksBodyIsIn) {
  for (const bn::epub::CssFamilyClass body : {bn::epub::CssFamilyClass::kSerif, bn::epub::CssFamilyClass::kSans}) {
    Fixture fixture;
    fixture.pageChrome = true;
    fixture.image = ImageWithDigits();
    BookBlock block;
    block.pieces = {BookStyle(RunOf(0, body)), BookText("xx xx")};
    fixture.Book("book", {{.imported = true, .blocks = {block}}}, 700, {}, {},
                 {.title = "a book", .contents = {{.depth = 0, .document = 0, .id = "", .label = "one"}}});
    fixture.Start();
    fixture.Settle();
    // The chosen typeface is the serif, whose letters are a pixel shorter than
    // those of the sans. Text in the sans would begin a pixel higher.
    EXPECT_EQ(fixture.LeftsAt(kHeadTop).size(), 5U) << int{std::to_underlying(body)};
    EXPECT_TRUE(fixture.LeftsAt(kHeadTop - 1).empty()) << int{std::to_underlying(body)};
    EXPECT_FALSE(fixture.LeftsAt(kFootTop, 150).empty()) << int{std::to_underlying(body)};
  }
}

TEST(BookViewer, TitlesAPageWithTheLastEntryOfItsChapterPlacedAtOrBeforeIt) {
  // The first chapter has three entries: one at its start, and two at an id in
  // its thirteenth paragraph, the second nested in the first. The second
  // chapter has none. Each title has its own length, so the number of glyphs
  // below the page identifies it.
  Fixture fixture;
  fixture.pageChrome = true;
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
  // Each page has eight paragraphs. The second page contains the id, but begins
  // before it, so it has the first entry's title. The third page begins after
  // the id.
  const std::vector<std::pair<std::uint32_t, std::size_t>> wanted = {{0, 2}, {8, 2}, {16, 6}};
  for (const auto& [block, glyphs] : wanted) {
    EXPECT_EQ(fixture.viewer->First().block, block);
    EXPECT_EQ(fixture.LeftsAt(kFootTop, 160).size(), glyphs) << block;
    fixture.Go(Button::kDown);
  }
  // The second chapter has no entry, so its pages have the title of the first
  // chapter's last entry.
  EXPECT_EQ(fixture.viewer->Chapter(), 1U);
  EXPECT_EQ(fixture.LeftsAt(kFootTop, 160).size(), 6U);
}

TEST(BookViewer, PlacesAnEntryWhoseIdItCannotFindAtItsChaptersStart) {
  Fixture fixture;
  fixture.pageChrome = true;
  fixture.image = ImageWithDigits();
  fixture.Book("book", {Short(24)}, 700, {}, {},
               {.title = "", .contents = {{.depth = 0, .document = 0, .id = "nowhere", .label = "abc"}}});
  fixture.Start();
  fixture.Settle();
  EXPECT_EQ(fixture.LeftsAt(kFootTop, 160).size(), 3U);
}

TEST(BookViewer, TitlesEachPageOfAChapterWithMoreEntriesThanItKeeps) {
  // One chapter has forty entries, more than the viewer keeps at once. Each
  // leads to an id at the start of one of its forty paragraphs. The labels have
  // one to seven letters in turn, so the number of glyphs below a page
  // identifies its entry. The contents list the entries in the chapter's order,
  // and then in reverse.
  constexpr std::size_t kEntries = 40;
  static_assert(kEntries > bn::reader::ChapterTitles::kEntriesBefore + bn::reader::ChapterTitles::kEntriesAfter);
  const auto letters = [](std::size_t entry) { return 1 + (entry % 7); };
  for (const bool reversed : {false, true}) {
    Fixture fixture;
    fixture.pageChrome = true;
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
    // Each page has eight paragraphs and the title of the entry at its first.
    // The test turns down to the chapter's last page and back up to its first.
    const std::vector<std::uint32_t> firsts = {0, 8, 16, 24, 32, 24, 16, 8, 0};
    for (std::size_t page = 0; page < firsts.size(); ++page) {
      if (page != 0) {
        fixture.Go(page < 5 ? Button::kDown : Button::kUp);
      }
      const std::uint32_t block = firsts[page];
      EXPECT_EQ(fixture.viewer->First().block, block) << (reversed ? "reversed, " : "") << "page " << page;
      EXPECT_EQ(fixture.LeftsAt(kFootTop, 160).size(), letters(block))
          << (reversed ? "reversed, " : "") << "page " << page;
    }
  }
}

TEST(BookViewer, LetsAnEntryPlacedAtTheChaptersStartTitleItBeforeOneItCouldNotPlace) {
  // An entry without an id belongs at the chapter's start. It titles the page
  // before an entry whose id the chapter does not have, even if the contents
  // list that entry later. Of two entries whose ids the chapter does not have,
  // the first in the contents titles the page.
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
    fixture.pageChrome = true;
    fixture.image = ImageWithDigits();
    fixture.Book("book", {Short(24)}, 700, {}, {}, {.title = "", .contents = contents});
    fixture.Start();
    fixture.Settle();
    EXPECT_EQ(fixture.LeftsAt(kFootTop, 160).size(), glyphs) << contents.front().label;
  }
}

// The left edges of the glyphs of a page number, such as "2/3", at the left of
// the line below the page. The glyphs are 10 pixels apart.
const std::vector<int> kThreeAtLeft = {kMargin, kMargin + 10, kMargin + 20};

TEST(BookViewer, NumbersEachPageOfAChapterOnceItHasCountedThePages) {
  // The chapters have three pages and two, of eight paragraphs each. The book
  // has no title and no contents. The page number is at the left of the line
  // below the page. The viewer draws the next page ahead into the same list of
  // glyphs, so the test reads the list as soon as a page is shown. The bitmap
  // of a glyph identifies its character.
  Fixture fixture;
  fixture.pageChrome = true;
  fixture.drawAhead = true;
  fixture.image = ImageWithDigits();
  fixture.Book("book", {Short(24), Short(12)});
  fixture.Start();
  fixture.TickUntilShown();
  // The viewer counts the chapter's pages after it shows the first page, which
  // therefore has no number yet.
  EXPECT_TRUE(fixture.LeftsAt(kFootTop, 150).empty());
  fixture.Settle();
  EXPECT_EQ(fixture.LinesThatBegin("book: chapter 1: 3 pages, counted in").size(), 1U);
  EXPECT_EQ(fixture.viewer->First().block, 0U);
  EXPECT_EQ(fixture.Refreshes(), (std::vector<RefreshMode>{RefreshMode::kFull}));
  // The viewer drew the second page ahead before the count, and again with its
  // number after the count: "2/3".
  fixture.Press(Button::kDown);
  fixture.TickUntilShown();
  EXPECT_EQ(fixture.viewer->First().block, 8U);
  EXPECT_EQ(fixture.LeftsAt(kFootTop, 150), kThreeAtLeft);
  const std::vector<std::uint32_t> second = fixture.PicturesAt(kFootTop, 150);
  ASSERT_EQ(second.size(), 3U);
  EXPECT_NE(second[0], second[2]);
  // "3/3".
  fixture.Settle();
  fixture.Press(Button::kDown);
  fixture.TickUntilShown();
  EXPECT_EQ(fixture.viewer->First().block, 16U);
  EXPECT_EQ(fixture.PicturesAt(kFootTop, 150), (std::vector<std::uint32_t>{second[2], second[1], second[2]}));
  fixture.Settle();
  fixture.Press(Button::kUp);
  fixture.TickUntilShown();
  EXPECT_EQ(fixture.PicturesAt(kFootTop, 150), second);
  // The first page now has its number: "1/3".
  fixture.Settle();
  fixture.Press(Button::kUp);
  fixture.TickUntilShown();
  const auto first = fixture.PicturesAt(kFootTop, 150);
  ASSERT_EQ(first.size(), 3U);
  EXPECT_NE(second[0], first[0]);
  EXPECT_EQ(second[1], first[1]);
  EXPECT_EQ(second[2], first[2]);
  fixture.Settle();
  EXPECT_EQ(fixture.Refreshes().size(), 5U);
  fixture.Press(Button::kRight);
  fixture.TickUntilShown();
  EXPECT_EQ(fixture.viewer->Chapter(), 1U);
  EXPECT_TRUE(fixture.LeftsAt(kFootTop, 150).empty());
  fixture.Settle();
  EXPECT_EQ(fixture.LinesThatBegin("book: chapter 2: 2 pages, counted in").size(), 1U);
  EXPECT_EQ(fixture.Refreshes().size(), 6U);
  // "2/2".
  fixture.Settle();
  fixture.Press(Button::kDown);
  fixture.TickUntilShown();
  EXPECT_EQ(fixture.PicturesAt(kFootTop, 150), (std::vector<std::uint32_t>{second[0], second[1], second[0]}));
  // While the chapter is shown, the viewer counts its pages only once.
  fixture.Settle();
  EXPECT_EQ(fixture.LinesThatBegin("book: chapter 2: 2 pages").size(), 1U);
}

TEST(BookViewer, ReturnsToTheCountedPagesOnceItHasCountedAChapterThatUpEntered) {
  // The chapter has 20 paragraphs. Its counted pages begin at paragraphs 0, 8,
  // and 16. The test reads the page numbers as the previous test does.
  Fixture fixture;
  fixture.pageChrome = true;
  fixture.drawAhead = true;
  fixture.image = ImageWithDigits();
  fixture.Book("book", {Short(20), Short(12)});
  fixture.Start();
  fixture.Settle();
  // "2/3".
  fixture.Press(Button::kDown);
  fixture.TickUntilShown();
  const std::vector<std::uint32_t> second = fixture.PicturesAt(kFootTop, 150);
  ASSERT_EQ(second.size(), 3U);
  // Up from the next chapter's first page fills the chapter's last page from
  // its end, from paragraph 12. The viewer keeps only the count of the chapter
  // shown, and this image has no checksum, so the viewer cannot save the other
  // counts. So the page has no number, and the viewer counts the chapter again
  // after it shows the page. Up then shows the counted page that contains
  // paragraph 11.
  fixture.Settle();
  fixture.Go(Button::kRight);
  fixture.Press(Button::kUp);
  fixture.TickUntilShown();
  EXPECT_EQ(fixture.viewer->Chapter(), 0U);
  EXPECT_EQ(fixture.viewer->First().block, 12U);
  EXPECT_TRUE(fixture.LeftsAt(kFootTop, 150).empty());
  fixture.Settle();
  fixture.Press(Button::kUp);
  fixture.TickUntilShown();
  EXPECT_EQ(fixture.viewer->First().block, 8U);
  EXPECT_EQ(fixture.PicturesAt(kFootTop, 150), second);
  // "3/3".
  fixture.Settle();
  fixture.Press(Button::kDown);
  fixture.TickUntilShown();
  EXPECT_EQ(fixture.viewer->First().block, 16U);
  EXPECT_EQ(fixture.PicturesAt(kFootTop, 150), (std::vector<std::uint32_t>{second[2], second[1], second[2]}));
  // The chapter's first page: "1/3".
  fixture.Settle();
  fixture.Go(Button::kUp);
  fixture.Press(Button::kUp);
  fixture.TickUntilShown();
  EXPECT_EQ(fixture.viewer->First().block, 0U);
  const std::vector<std::uint32_t> first = fixture.PicturesAt(kFootTop, 150);
  ASSERT_EQ(first.size(), 3U);
  EXPECT_NE(first[0], second[0]);
  EXPECT_NE(first[0], second[2]);
  EXPECT_EQ(first[1], second[1]);
  EXPECT_EQ(first[2], second[2]);
}

// The serif, the sans, and the monospace face in four styles each, and the
// fallback, all at 20 and 30: 26 faces.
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

// A chapter of six pages that uses more faces than the image holds at once.
// Each page follows a page break. The pages are in the plain serif, the serif's
// four styles at 30, those of the sans, those of the monospace face, and the
// serif's and the monospace face's four styles at 20. In a book with a chapter
// that is not imported, the sans's text uses the serif, and the other faces are
// still too many.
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
  // Before Down lays out a page, the image holds at most eight faces, so it can
  // hold every face that the page uses.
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

  // The count would need to hold every face that the chapter uses, more than
  // the image holds at once (draw::FontImage::kMostHeld). It would then lay out
  // some text in another face than Down does, so the viewer stops the count.
  Fixture fixture;
  fixture.pageChrome = true;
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

// Returns whether the viewer stopped counting a chapter because the image
// already held every face that it can.
bool ImageIsFull(const Fixture& fixture) {
  return fixture.Said("since the fonts image could not hold all of its faces at once");
}

// Returns the position and the size of each glyph on the panel from row `top`
// down. The size identifies the face of a test image.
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
  // The screens that replace the page, each drawn after the viewer has counted
  // the book's first chapter: the menu, the note of a second chapter that was
  // refused, the note that a second chapter is being prepared, and the plain
  // page and the cover for sleep.
  enum class Screen : std::uint8_t { kMenu, kNote, kImportNote, kPlainSleep, kCover };
  const auto drawn = [](const BookChapter& first, Screen screen, bool full) {
    Fixture fixture;
    fixture.pageChrome = true;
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
        // Each reading of the clock advances it by a tenth of a second, so the
        // import soon takes long enough for its note.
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
  // The band is over the last page of a book. There is no next page to draw
  // ahead, so the list of glyphs still has those of the page shown.
  const auto drawn = [](const BookChapter& chapter, int pages, bool full) {
    Fixture fixture;
    fixture.pageChrome = true;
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
    // After sleep, the firmware starts again at the page shown. The viewer
    // draws that page, and then counts the chapter, which fills the image.
    fixture.StartAgain();
    EXPECT_EQ(fixture.Where(), "chapter 1 at " + std::to_string(pages - 1) + "+0");
    EXPECT_EQ(ImageIsFull(fixture), full);
    const auto page = PlacedFrom(fixture, 0);
    fixture.viewer->Sleep();
    fixture.Settle();
    EXPECT_TRUE(fixture.Said("book: asleep, the screen shows a band over the page")) << fixture.AllLines();
    // The page's text in the upper half of the panel must not change.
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
  fixture.pageChrome = true;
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
  // After the viewer has saved the place, the count still keeps the device
  // awake. The viewer counts at most one page in each turn.
  fixture.clock.now += BookViewer::kSaveAfterUs + 1000;
  fixture.display.busy = false;
  fixture.viewer->Tick();
  ASSERT_EQ(fixture.viewer->PlacesSaved(), 1U);
  ASSERT_TRUE(fixture.viewer->Counting()) << fixture.AllLines();
  EXPECT_FALSE(fixture.viewer->Idle());
  fixture.Settle();
  EXPECT_EQ(fixture.LinesThatBegin("book: chapter 1: 5 pages, counted in").size(), 1U) << fixture.AllLines();
  EXPECT_FALSE(fixture.viewer->Counting());
  EXPECT_TRUE(fixture.viewer->Idle());
}

TEST(BookViewer, CutsATitleTooLongForItsLineShortWithAnEllipsis) {
  // A title of 24 letters and two spaces is 248 pixels wide, more than the 192
  // between the margins. Its first 17 letters, with the two spaces between
  // them, put the ellipsis at 180 pixels, and it ends at 190. With one more
  // letter, it would end at 200. The line below the page also reserves 38
  // pixels for "100%" and a gap of 24. That leaves 68 pixels around the middle
  // for five letters and the ellipsis, even for a title over 160 bytes.
  std::string longer = "abcdefgh";
  while (longer.size() < 170) {
    longer += " abcdefgh";
  }
  static_assert(bn::ui::MenuDrawer::kMostLineBytes < 170);
  for (const std::string& title : {std::string("abcdefgh abcdefgh abcdefgh"), longer}) {
    Fixture fixture;
    fixture.pageChrome = true;
    fixture.image = ImageWithDigits();
    fixture.Book("book", {Short(1)}, 700, {}, {},
                 {.title = title, .contents = {{.depth = 0, .document = 0, .id = "", .label = title}}});
    fixture.Start();
    fixture.Settle();
    for (const int top : {kHeadTop, kFootTop}) {
      const bool header = top == kHeadTop;
      const auto lefts = fixture.LeftsAt(top, header ? 216 : 160);
      ASSERT_EQ(lefts.size(), header ? 18U : 6U) << title.size() << " bytes, at " << top;
      EXPECT_EQ(lefts.front(), header ? 25 : 90);
      EXPECT_EQ(lefts.back(), header ? 205 : 140);
      if (header) {
        EXPECT_EQ(lefts[8], kMargin + 86);
      } else {
        EXPECT_EQ(RightLabel(fixture, top), "100%");
      }
      std::size_t ellipses = 0;
      for (const BookViewer::Placed& placed : fixture.viewer->Glyphs()) {
        if (placed.y == top && placed.width == WidthIn(kRegular, 20) + 2) {
          EXPECT_EQ(placed.x, lefts.back());
          ++ellipses;
        }
      }
      EXPECT_EQ(ellipses, 1U) << title.size() << " bytes, at " << top;
    }
  }
}

}  // namespace
