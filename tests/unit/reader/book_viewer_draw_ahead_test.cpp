#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "books/trace_ids.h"
#include "bundle_builder.h"
#include "core/trace.h"  // IWYU pragma: keep (default BN_TRACE_LEVEL)
#include "core/trace_stream.h"
#include "display_fakes.h"
#include "epub/import_reason.h"
#include "epub/segment.h"
#include "font_image.h"
#include "hw/plane_controller.h"
#include "picture_books.h"
#include "reader/book_viewer.h"
#include "trace_fakes.h"
#include "viewer_fixture.h"

// The pages that the book viewer lays out, draws and writes ahead.

namespace {

using bn::core::Button;
using bn::core::RefreshMode;
using bn::reader::BookViewer;
using bn::test::BookBlock;
using bn::test::BookChapter;
using bn::test::BookParagraph;
using bn::test::BookPicture;
using bn::test::BookPictureBlock;
using bn::test::BookStyle;
using bn::test::BookText;
using bn::test::FakeDisplay;
using bn::test::PictureFile;
using bn::test::viewer::EndsEarly;
using bn::test::viewer::Fixture;
using bn::test::viewer::LevelsPng;
using bn::test::viewer::LongChapter;
using bn::test::viewer::PictureTop;
using bn::test::viewer::RunOf;
using bn::test::viewer::Short;
using Op = FakeDisplay::Op;

// ---- The page after laid out ahead ----

// The glyphs of the page drawn, each as its position, its size, and which
// picture it is.
std::vector<std::array<std::int64_t, 5>> PlacedOf(const BookViewer& viewer) {
  std::vector<std::array<std::int64_t, 5>> placed;
  for (const BookViewer::Placed& glyph : viewer.Glyphs()) {
    placed.push_back({glyph.x, glyph.y, glyph.width, glyph.height, glyph.picture});
  }
  return placed;
}

TEST(BookViewer, CanDeferLayoutUntilTheRefreshEndsAndStillPrepareTheNextPage) {
  for (const bool during : {true, false}) {
    Fixture fixture;
    if (!during) {
      fixture.layoutDuringRefresh = []() noexcept { return false; };
    }
    // Leave layout unfinished in the tick that starts the refresh.
    fixture.clock.step = 30'000;
    fixture.drawAhead = true;
    fixture.Book("book", {Short(30)});
    fixture.Start();
    fixture.TickUntilRefreshing();
    ASSERT_TRUE(fixture.display.busy);
    EXPECT_EQ(fixture.viewer->WorkWaiting(), during);
    fixture.clock.step = 10;
    fixture.TickWhileBusy();
    fixture.Settle();
    const std::size_t from = fixture.display.calls.size();
    fixture.Go(Button::kDown);
    ASSERT_LT(from, fixture.display.calls.size());
    EXPECT_EQ(fixture.display.calls[from].op, Op::kRefresh);
    EXPECT_EQ(fixture.Where(), "chapter 1 at 9+0");
  }
}

TEST(BookViewer, StartsLayoutWhenAllowedWhileTheRefreshIsStillBusy) {
  static bool ready = false;
  ready = false;
  Fixture fixture;
  fixture.layoutDuringRefresh = []() noexcept { return ready; };
  fixture.clock.step = 30'000;
  fixture.Book("book", {Short(30)});
  fixture.Start();
  fixture.TickUntilRefreshing();
  ASSERT_TRUE(fixture.display.busy);
  EXPECT_FALSE(fixture.viewer->WorkWaiting());
  ready = true;
  EXPECT_TRUE(fixture.viewer->WorkWaiting());
  // A poll that exhausts the turn leaves even the first layout step for later.
  bn::test::TraceFixture<128> trace;
  fixture.viewer->Tick();
  EXPECT_TRUE(bn::test::ArgsOf(trace, bn::reader::kSpanViewerLayoutAhead).empty());
  EXPECT_TRUE(fixture.viewer->WorkWaiting());
  fixture.clock.step = 10;
  fixture.TickWhileBusy();
  EXPECT_EQ(bn::test::ArgsOf(trace, bn::reader::kSpanViewerLayoutAhead).empty(), BN_TRACE_LEVEL < 3);
  fixture.Settle();
  fixture.Go(Button::kDown);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 9+0");
}

TEST(BookViewer, LaysOutThePageAfterTheOneShownAheadAsItWouldAfterThePress) {
  // Two paragraphs of long words, inside which lines end, over many pages.
  constexpr std::array<std::string_view, 5> kWords = {"considerable", "understanding", "of", "extraordinary",
                                                      "development"};
  std::string text;
  for (std::size_t word = 0; word < 120; ++word) {
    text += kWords.at(word % kWords.size());
    text += ' ';
  }
  text.pop_back();
  const std::vector<BookChapter> book = {{.imported = true, .blocks = {BookParagraph(text), BookParagraph(text)}}};
  // Each page laid out ahead while the one before it was shown.
  Fixture ahead;
  ahead.Book("book", book);
  ahead.Start();
  ahead.Settle();
  // Each page laid out after its press: Down, and Down again while the panel
  // writes the page that the first Down requested. The second press makes the
  // viewer abandon that page before it is shown and before the viewer lays out
  // anything after it ahead.
  Fixture after;
  after.Book("book", book);
  after.Start();
  after.Settle();
  bool hyphens = false;
  for (int pages = 0; pages < 3; ++pages) {
    ahead.Go(Button::kDown);
    ahead.Go(Button::kDown);
    after.Press(Button::kDown);
    after.TickUntilWritten();
    after.Press(Button::kDown);
    after.Settle();
    ASSERT_EQ(ahead.Where(), after.Where()) << pages;
    ASSERT_EQ(ahead.viewer->Lines().size(), after.viewer->Lines().size()) << pages;
    EXPECT_EQ(PlacedOf(*ahead.viewer), PlacedOf(*after.viewer)) << pages;
    for (const bn::layout::ChapterLine& line : ahead.viewer->Lines()) {
      hyphens = hyphens || line.Is(bn::layout::kLineHyphen);
    }
  }
  EXPECT_TRUE(hyphens);
  // The first viewer logs that for every page it showed after the first, and
  // the second for none.
  EXPECT_EQ(ahead.LinesThatBegin("book: chapter ").size(), 7U);
  for (const std::string& line : ahead.LinesThatBegin("book: chapter ")) {
    EXPECT_EQ(line.find(" (laid out ahead in ") != std::string::npos, line.find(" at 0+0,") == std::string::npos)
        << line;
  }
  EXPECT_FALSE(after.Said(" (laid out ahead in ")) << after.AllLines();
}

TEST(BookViewer, DiscardsThePageAfterPartlyLaidOutAheadForAPressOtherThanDown) {
  for (const Button button : {Button::kUp, Button::kRight, Button::kLeft}) {
    Fixture fixture;
    fixture.Book("book", {Short(60), Short(30)});
    fixture.Start();
    fixture.Settle();
    fixture.Go(Button::kDown);
    ASSERT_EQ(fixture.Where(), "chapter 1 at 9+0");
    // Down again, with the refresh left running while the viewer lays out the
    // page after ahead a step at a time. Part of the way through, another
    // press, which waits for the refresh.
    fixture.clock.step = 30000;
    fixture.Press(Button::kDown);
    const std::size_t refreshes = fixture.display.Count(Op::kRefresh);
    for (int turn = 0; turn < 100 && fixture.display.Count(Op::kRefresh) == refreshes; ++turn) {
      fixture.display.busy = false;
      fixture.viewer->Tick();
    }
    ASSERT_GT(fixture.display.Count(Op::kRefresh), refreshes);
    fixture.viewer->Tick();
    fixture.viewer->Tick();
    fixture.Press(button);
    fixture.clock.step = 10;
    fixture.Settle();
    EXPECT_FALSE(fixture.Said("could not lay out")) << fixture.AllLines();
    // Left from the first chapter has none before it to go to.
    EXPECT_EQ(fixture.Where(), button == Button::kUp      ? "chapter 1 at 9+0"
                               : button == Button::kRight ? "chapter 2 at 0+0"
                                                          : "chapter 1 at 18+0")
        << fixture.AllLines();
    // And the viewer lays out pages as usual after it.
    fixture.Go(Button::kDown);
    EXPECT_FALSE(fixture.Said("could not lay out")) << fixture.AllLines();
  }
}

TEST(BookViewer, LaysOutPagesAsUsualAfterAbandoningOneForAPressTheOtherWay) {
  for (int ticks = 1; ticks <= 8; ++ticks) {
    Fixture fixture;
    fixture.Book("book", {Short(30), Short(60)});
    fixture.Start();
    fixture.Settle();
    // Right, and then Left while the viewer opens the next chapter or lays out
    // its first page, a step at a time.
    fixture.clock.step = 30000;
    fixture.Press(Button::kRight);
    for (int turn = 0; turn < ticks; ++turn) {
      fixture.viewer->Tick();
    }
    fixture.Press(Button::kLeft);
    fixture.clock.step = 10;
    fixture.Settle();
    ASSERT_EQ(fixture.Where(), "chapter 1 at 0+0") << ticks;
    fixture.Go(Button::kDown);
    EXPECT_EQ(fixture.Where(), "chapter 1 at 9+0") << ticks;
    fixture.Go(Button::kRight);
    EXPECT_EQ(fixture.Where(), "chapter 2 at 0+0") << ticks;
    EXPECT_FALSE(fixture.Said("could not lay out")) << ticks << "\n" << fixture.AllLines();
  }
}

TEST(BookViewer, LaysOutThePageAfterAheadInTurnsShorterThanASlice) {
  Fixture fixture;
  // The longest block a segment allows, less the line end it leaves room for.
  std::string text;
  for (std::uint32_t word = 0; word < (bn::epub::kSegmentMostBlockCharacters - 1) / 5; ++word) {
    text += "xxxx ";
  }
  fixture.Book("book", {{.imported = true, .blocks = {BookParagraph(text)}}});
  fixture.clock.step = 500;
  fixture.Start();
  fixture.Settle();
  // Far down the block, where the pager lays out the page after from the
  // block's start.
  for (int page = 0; page < 5; ++page) {
    fixture.Go(Button::kDown);
  }
  fixture.Press(Button::kDown);
  fixture.TickUntilShown();
  ASSERT_EQ(fixture.viewer->Shown(), 7U);
  // A press waits behind a turn of that work for no longer than kAheadSliceUs
  // and a step of the pager.
  std::uint64_t longest = 0;
  int turns = 0;
  for (; turns < 100000 && fixture.viewer->WorkWaiting(); ++turns) {
    fixture.display.busy = false;
    const std::uint64_t before = fixture.clock.now;
    fixture.viewer->Tick();
    longest = std::max(longest, fixture.clock.now - before);
  }
  EXPECT_GT(turns, 10);
  EXPECT_LT(longest, BookViewer::kAheadSliceUs + 5000);
  // And the page it laid out is the page that Down shows.
  fixture.clock.step = 10;
  fixture.Go(Button::kDown);
  EXPECT_EQ(fixture.viewer->Shown(), 8U);
  const std::vector<std::string> pages = fixture.LinesThatBegin("book: chapter ");
  ASSERT_FALSE(pages.empty());
  EXPECT_NE(pages.back().find(" (laid out ahead in "), std::string::npos) << pages.back();
}

// ---- The page after drawn and written ahead ----

TEST(BookViewer, DrawsAndWritesThePageAfterAheadSoThatDownOnlyStartsItsRefresh) {
  Fixture fixture;
  fixture.drawAhead = true;
  fixture.Book("book", {Short(30)});
  fixture.Start();
  fixture.Settle();
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");

  const std::size_t from = fixture.display.calls.size();
  fixture.Go(Button::kDown);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 9+0");
  // The first call that the panel received after the press was its refresh.
  ASSERT_LT(from, fixture.display.calls.size());
  EXPECT_EQ(fixture.display.calls[from].op, Op::kRefresh);
  EXPECT_EQ(fixture.display.calls[from].mode, RefreshMode::kFast);
  const std::vector<std::string> pages = fixture.LinesThatBegin("book: chapter 1 at ");
  ASSERT_EQ(pages.size(), 2U) << fixture.AllLines();
  EXPECT_EQ(pages[0].find(" ahead in "), std::string::npos) << pages[0];
  EXPECT_NE(pages[1].find(", drawn 0 ms (drawn ahead in "), std::string::npos) << pages[1];
  const std::vector<std::string> panel = fixture.LinesThatBegin("book: the panel: ");
  ASSERT_EQ(panel.size(), 2U) << fixture.AllLines();
  EXPECT_NE(panel[1].find(" (written ahead in "), std::string::npos) << panel[1];
  for (const std::string& line : fixture.Lines()) {
    EXPECT_LT(line.size(), bn::core::kMaxTextLength) << line;
  }
}

TEST(BookViewer, ShowsThePagesItDrawsAheadAsItShowsThemDrawnAfterThePress) {
  // The same presses, with drawing ahead and without: the same pages, and the
  // same panel after each press, grays included.
  std::array<std::vector<std::string>, 2> where;
  std::array<std::vector<std::vector<std::uint8_t>>, 2> glass;
  for (std::size_t run = 0; run < 2; ++run) {
    Fixture fixture;
    fixture.drawAhead = run == 1;
    fixture.Book("book", {Short(30), Short(30), Short(30)});
    fixture.Start();
    fixture.Settle();
    const auto keep = [&] {
      where[run].push_back(fixture.Where());
      glass[run].push_back(fixture.display.shownLevels);
    };
    keep();
    for (const Button button : {Button::kDown, Button::kDown, Button::kUp, Button::kDown, Button::kRight, Button::kDown,
                                Button::kLeft, Button::kDown}) {
      fixture.Go(button);
      keep();
    }
    // Another size, chosen in the menu, in which the page drawn ahead was not
    // laid out: the viewer shows the page about where the page shown began, in
    // the new size.
    ASSERT_TRUE(fixture.ChooseText("Size", "Small"));
    fixture.Settle();
    keep();
    fixture.Go(Button::kDown);
    keep();
  }
  ASSERT_EQ(where[0].size(), where[1].size());
  for (std::size_t i = 0; i < where[0].size(); ++i) {
    EXPECT_EQ(where[1][i], where[0][i]) << "after press " << i;
    EXPECT_TRUE(glass[1][i] == glass[0][i]) << "after press " << i << ", at " << where[0][i];
  }
}

TEST(BookViewer, DrawsAndWritesTheFirstPageOfTheNextChapterAheadSoThatDownOnlyStartsItsRefresh) {
  Fixture fixture;
  fixture.drawAhead = true;
  // The second chapter has nothing in it.
  fixture.Book("book", {Short(12), Short(0), Short(20)});
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kDown);
  ASSERT_EQ(fixture.Where(), "chapter 1 at 9+0");
  EXPECT_FALSE(fixture.viewer->WorkWaiting());

  std::size_t from = fixture.display.calls.size();
  fixture.Go(Button::kDown);
  EXPECT_EQ(fixture.Where(), "chapter 3 at 0+0");
  ASSERT_LT(from, fixture.display.calls.size());
  EXPECT_EQ(fixture.display.calls[from].op, Op::kRefresh);
  const std::string page = fixture.LinesThatBegin("book: chapter 3 at 0+0").back();
  EXPECT_NE(page.find(" (laid out ahead in "), std::string::npos) << page;
  EXPECT_NE(page.find(", drawn 0 ms (drawn ahead in "), std::string::npos) << page;
  const std::string panel = fixture.LinesThatBegin("book: the panel: ").back();
  EXPECT_NE(panel.find(" (written ahead in "), std::string::npos) << panel;

  // From there, the viewer works ahead as from any other page.
  from = fixture.display.calls.size();
  fixture.Go(Button::kDown);
  EXPECT_EQ(fixture.Where(), "chapter 3 at 9+0");
  EXPECT_EQ(fixture.display.calls[from].op, Op::kRefresh);
  // Up from a chapter's first page fills the page before up from its end.
  fixture.Go(Button::kUp);
  fixture.Go(Button::kUp);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 3+0");
}

TEST(BookViewer, ShowsTheSamePagesAcrossChaptersWithTheirFirstPagesDrawnAheadAndWithout) {
  // Chapters of one page to three, each with a title, and the lines above and
  // below each page: the chapter's title, the page's number in the chapter, and
  // how much of the book the page ends.
  bn::test::BookTables tables;
  for (std::uint16_t chapter = 0; chapter < 4; ++chapter) {
    tables.contents.push_back({.depth = 0,
                               .document = chapter,
                               .id = "",
                               .label = std::string(std::size_t{4} + chapter, static_cast<char>('a' + chapter))});
  }
  constexpr std::array kPresses = {
      Button::kDown,  Button::kDown, Button::kDown, Button::kDown, Button::kDown, Button::kDown, Button::kUp,
      Button::kUp,    Button::kUp,   Button::kUp,   Button::kDown, Button::kDown, Button::kLeft, Button::kDown,
      Button::kRight, Button::kDown, Button::kUp,   Button::kUp,   Button::kUp,   Button::kUp,   Button::kUp};
  std::array<std::vector<std::string>, 2> where;
  std::array<std::vector<std::vector<std::uint8_t>>, 2> glass;
  std::array<std::size_t, 2> drawnAhead{};
  for (std::size_t run = 0; run < 2; ++run) {
    Fixture fixture;
    // With a checksum of the fonts, the viewer keeps the chapters' page counts.
    fixture.image = bn::test::WithLines(bn::test::viewer::ImageWithDigits(), {}, 0);
    fixture.pageChrome = true;
    fixture.drawAhead = true;
    fixture.Book("book", {Short(6), Short(20), Short(3), Short(12)}, 700, {}, {}, tables);
    fixture.Start();
    fixture.Settle();
    for (const Button button :
         {Button::kRight, Button::kRight, Button::kRight, Button::kLeft, Button::kLeft, Button::kLeft}) {
      fixture.Go(button);
    }
    ASSERT_EQ(fixture.Where(), "chapter 1 at 0+0");
    fixture.StartAgain();
    // The first run presses as soon as a page is shown, before the viewer has
    // done anything for the next, and the second lets the viewer finish.
    for (const Button button : kPresses) {
      fixture.Press(button);
      fixture.TickUntilShown();
      if (run == 1) {
        fixture.Settle();
      }
      where[run].push_back(fixture.Where());
      glass[run].push_back(fixture.display.shownLevels);
    }
    for (const std::string& line : fixture.LinesThatBegin("book: chapter ")) {
      if (line.find(" at 0+0") != std::string::npos && line.find(" (drawn ahead in ") != std::string::npos) {
        ++drawnAhead[run];
      }
    }
  }
  EXPECT_EQ(drawnAhead[0], 1U) << "the page after the one that the book opened at";
  EXPECT_GE(drawnAhead[1], 5U);
  std::set<std::string> chapters;
  for (std::size_t i = 0; i < kPresses.size(); ++i) {
    EXPECT_EQ(where[1][i], where[0][i]) << "after press " << i;
    EXPECT_TRUE(glass[1][i] == glass[0][i]) << "after press " << i << ", at " << where[0][i];
    chapters.insert(where[0][i].substr(0, 9));
  }
  EXPECT_EQ(chapters.size(), 4U);
}

// Shows the last page of the second of three chapters, presses `button` after
// each of several numbers of turns of the work ahead that follows, and expects
// the page at `where`, the same however far that work got. Returns how far the
// work on that page had got at the presses.
std::set<std::string> PressWhileFindingTheNextChapter(Button button, const char* where) {
  std::vector<std::uint8_t> wanted;
  std::set<std::string> depths;
  for (int turns = 0; turns < 120; turns += 3) {
    Fixture fixture;
    fixture.drawAhead = true;
    fixture.Book("book", {Short(3), Short(12), Short(20)});
    fixture.Start();
    fixture.Settle();
    fixture.Go(Button::kRight);
    fixture.Press(Button::kDown);
    fixture.TickUntilShown();
    EXPECT_EQ(fixture.Where(), "chapter 2 at 9+0");
    fixture.clock.step = 1000;
    for (int turn = 0; turn < turns; ++turn) {
      fixture.display.busy = false;
      fixture.viewer->Tick();
    }
    fixture.clock.step = 10;
    fixture.Go(button);
    EXPECT_EQ(fixture.Where(), where) << turns << "\n" << fixture.AllLines();
    if (turns == 0) {
      wanted = fixture.display.shownLevels;
    }
    EXPECT_TRUE(fixture.display.shownLevels == wanted) << where << " after " << turns << " turns";
    EXPECT_EQ(fixture.viewer->Shown(), 4U) << turns;
    const std::string page = fixture.LinesThatBegin("book: chapter ").back();
    const std::string panel = fixture.LinesThatBegin("book: the panel: ").back();
    depths.insert(panel.find(" (written ahead in ") != std::string::npos   ? "written"
                  : page.find(" (drawn ahead in ") != std::string::npos    ? "drawn"
                  : page.find(" (laid out ahead in ") != std::string::npos ? "set"
                                                                           : "nothing");
    // Whatever the press abandoned, the presses after it turn pages as usual.
    fixture.Go(Button::kDown);
    fixture.Go(Button::kUp);
    EXPECT_EQ(fixture.Where(), where) << turns;
    EXPECT_FALSE(fixture.Said("could not")) << fixture.AllLines();
    if (testing::Test::HasFailure()) {
      break;
    }
  }
  return depths;
}

TEST(BookViewer, ShowsTheNextChaptersFirstPageForDownAtAnyStageOfFindingItAhead) {
  EXPECT_EQ(PressWhileFindingTheNextChapter(Button::kDown, "chapter 3 at 0+0"),
            (std::set<std::string>{"drawn", "nothing", "set", "written"}));
}

TEST(BookViewer, ShowsTheNextChapterForRightAtAnyStageOfFindingItsFirstPageAhead) {
  const std::set<std::string> depths = PressWhileFindingTheNextChapter(Button::kRight, "chapter 3 at 0+0");
  EXPECT_FALSE(depths.contains("written"));
  EXPECT_FALSE(depths.contains("drawn"));
}

TEST(BookViewer, ShowsThePageBeforeForUpAtAnyStageOfFindingTheNextChaptersFirstPageAhead) {
  const std::set<std::string> depths = PressWhileFindingTheNextChapter(Button::kUp, "chapter 2 at 0+0");
  EXPECT_FALSE(depths.contains("written"));
  EXPECT_FALSE(depths.contains("drawn"));
}

TEST(BookViewer, ShowsTheChapterBeforeForLeftAtAnyStageOfFindingTheNextChaptersFirstPageAhead) {
  const std::set<std::string> depths = PressWhileFindingTheNextChapter(Button::kLeft, "chapter 1 at 0+0");
  EXPECT_FALSE(depths.contains("written"));
  EXPECT_FALSE(depths.contains("drawn"));
}

TEST(BookViewer, ReachesTheNextChapterWhereTheCardFailsAnyReadOfItAhead) {
  Fixture reference;
  reference.drawAhead = true;
  reference.Book("book", {Short(12), Short(20)});
  reference.Start();
  reference.Settle();
  reference.Go(Button::kDown);
  reference.Go(Button::kDown);
  ASSERT_EQ(reference.Where(), "chapter 2 at 0+0");
  int failed = 0;
  for (int after = 0; after < 100; ++after) {
    Fixture fixture;
    fixture.drawAhead = true;
    fixture.Book("book", {Short(12), Short(20)});
    fixture.Start();
    fixture.Settle();
    fixture.Press(Button::kDown);
    fixture.TickUntilShown();
    const std::vector<std::uint8_t> image = fixture.display.shown;
    fixture.storage.failReadAfter = after;
    fixture.Settle();
    fixture.storage.failReadAfter = -1;
    EXPECT_EQ(fixture.Where(), "chapter 1 at 9+0") << after;
    EXPECT_EQ(fixture.display.shown, image) << after;
    if (fixture.storage.readsFailed == 0) {
      break;
    }
    ++failed;
    fixture.Go(Button::kDown);
    EXPECT_EQ(fixture.Where(), "chapter 2 at 0+0") << after << "\n" << fixture.AllLines();
    EXPECT_EQ(fixture.display.shown, reference.display.shown) << after;
  }
  EXPECT_GE(failed, 2);
}

TEST(BookViewer, LaysOutThePageBeforeAheadWhereThePageAfterIsANoteOrThereIsNone) {
  using bn::test::viewer::CutShort;
  using bn::test::viewer::Refused;
  constexpr auto kReason = bn::epub::ImportReason::kNoMemory;
  for (const std::vector<BookChapter>& book :
       {std::vector<BookChapter>{Short(12), Refused(kReason)}, {CutShort(12, kReason), Short(3)}, {Short(12)}}) {
    Fixture fixture;
    fixture.drawAhead = true;
    fixture.Book("book", book);
    fixture.Start();
    fixture.Settle();
    fixture.Go(Button::kDown);
    ASSERT_EQ(fixture.Where(), "chapter 1 at 9+0");
    fixture.Go(Button::kUp);
    EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
    const std::string page = fixture.LinesThatBegin("book: chapter 1 at 0+0").back();
    EXPECT_NE(page.find(" (laid out ahead in "), std::string::npos) << page;
  }
}

// A chapter of a page of nine lines, and after it a page that begins with a
// picture.
BookChapter WithAPictureAfter() {
  BookChapter chapter = Short(9);
  chapter.blocks.push_back(BookPictureBlock(0, 40, 30));
  for (int block = 0; block < 16; ++block) {
    chapter.blocks.push_back(BookParagraph("xx"));
  }
  return chapter;
}

bool PutWithAPictureAfter(Fixture& fixture, const std::vector<BookChapter>& after = {}) {
  std::vector<BookChapter> chapters = {WithAPictureAfter()};
  chapters.insert(chapters.end(), after.begin(), after.end());
  const std::vector<PictureFile> files = {{.name = "a.png", .bytes = LevelsPng(40, 30)}};
  return bn::test::PutPictureBook(fixture.storage, "/books/book.epub", Fixture::BundleOf("book"), files, chapters);
}

TEST(BookViewer, TriesTwiceAtAPressWhateverTheCardFailedBeforeIt) {
  std::size_t failed = 0;
  Fixture reference;
  reference.drawAhead = true;
  reference.Book("book", {LongChapter()});
  reference.Start();
  reference.Settle();
  Fixture fixture;
  fixture.drawAhead = true;
  fixture.Book("book", {LongChapter()});
  fixture.Start();
  fixture.Settle();
  for (int page = 0; page < 60; ++page) {
    // The card fails a read while the page rests, and then the press's first.
    fixture.Press(Button::kDown);
    fixture.TickUntilShown();
    fixture.storage.readsFailed = 0;
    fixture.storage.failReadAfter = 0;
    fixture.Settle();
    const bool failedAtRest = fixture.storage.readsFailed != 0;
    failed += failedAtRest ? 1 : 0;
    const int refused = fixture.storage.refused;
    fixture.storage.failReadAfter = failedAtRest ? 0 : -1;
    fixture.Go(Button::kDown);
    fixture.storage.failReadAfter = -1;
    reference.Go(Button::kDown);
    reference.Go(Button::kDown);
    ASSERT_EQ(fixture.Where(), reference.Where()) << "page " << page << "\n" << fixture.AllLines();
    ASSERT_EQ(fixture.display.shown, reference.display.shown) << "page " << page;
    EXPECT_EQ(fixture.storage.refused, refused) << "page " << page << ": the press read a file that had failed";
  }
  EXPECT_GE(failed, 2U);
}

TEST(BookViewer, DiscardsThePageAfterWhereTheCardFailsAsItDrawsThePageAheadAndDrawsItAtThePress) {
  std::size_t discarded = 0;
  std::size_t failed = 0;
  Fixture reference;
  reference.drawAhead = true;
  reference.Book("book", {LongChapter()});
  reference.Start();
  reference.Settle();
  Fixture fixture;
  fixture.drawAhead = true;
  fixture.Book("book", {LongChapter()});
  fixture.Start();
  fixture.Settle();
  for (int page = 0; page < 60; ++page) {
    // The card fails one of the reads that follow the page's refresh: the
    // first, or one of the next few.
    reference.Go(Button::kDown);
    fixture.Press(Button::kDown);
    fixture.TickUntilShown();
    const std::vector<std::uint8_t> image = fixture.display.shown;
    const std::size_t notDrawn = fixture.LinesThatBegin("book: the drawer could not read chapter ").size();
    fixture.storage.readsFailed = 0;
    fixture.storage.failReadAfter = page % 3;
    fixture.Settle();
    fixture.storage.failReadAfter = -1;
    ASSERT_EQ(fixture.Where(), reference.Where()) << "page " << page;
    ASSERT_EQ(fixture.display.shown, image) << "page " << page;
    if (fixture.storage.readsFailed == 0) {
      continue;
    }
    ++failed;
    const bool drawing = fixture.LinesThatBegin("book: the drawer could not read chapter ").size() > notDrawn;
    // The press shows the page whole, whatever had been drawn of it.
    reference.Go(Button::kDown);
    fixture.Go(Button::kDown);
    ASSERT_EQ(fixture.Where(), reference.Where()) << "page " << page << "\n" << fixture.AllLines();
    ASSERT_EQ(fixture.display.shown, reference.display.shown) << "page " << page << "\n" << fixture.AllLines();
    if (drawing) {
      ++discarded;
      EXPECT_EQ(fixture.LinesThatBegin("book: chapter 1 at ").back().find("drawn ahead in "), std::string::npos)
          << fixture.LinesThatBegin("book: chapter 1 at ").back();
    }
  }
  EXPECT_GE(failed, 2U);
  EXPECT_GE(discarded, 1U);
}

TEST(BookViewer, ShowsThePageAfterForADownPressedAtAnyStageOfDrawingItAhead) {
  // The page Down shows, with nothing drawn ahead.
  Fixture plain;
  ASSERT_TRUE(PutWithAPictureAfter(plain));
  plain.Start();
  plain.Settle();
  plain.Go(Button::kDown);
  const std::vector<std::uint8_t> wanted = plain.display.shownLevels;
  ASSERT_EQ(plain.Where(), "chapter 1 at 9+0");
  ASSERT_EQ(PictureTop(plain, 24, 40, 30), 24);
  // Down after more and more turns of the work ahead, on a clock slow enough to
  // spread the work over many turns. The viewer lays out the page after while
  // the page before is shown. Down comes once it has, then while the viewer
  // draws the page, while the viewer makes its picture, while the panel writes
  // it ahead, and once the panel has written it.
  std::set<std::string> depths;
  for (int turns = 0; turns < 150; turns += 3) {
    Fixture fixture;
    fixture.drawAhead = true;
    ASSERT_TRUE(PutWithAPictureAfter(fixture));
    fixture.Start();
    fixture.TickUntilShown();
    fixture.clock.step = 2000;
    for (int turn = 0; turn < turns; ++turn) {
      fixture.display.busy = false;
      fixture.viewer->Tick();
    }
    fixture.clock.step = 10;
    fixture.Go(Button::kDown);
    EXPECT_EQ(fixture.Where(), "chapter 1 at 9+0") << turns;
    EXPECT_TRUE(fixture.display.shownLevels == wanted) << "Down after " << turns << " turns";
    EXPECT_EQ(fixture.viewer->Shown(), 2U) << turns;
    const std::vector<std::string> pages = fixture.LinesThatBegin("book: chapter 1 at ");
    const std::vector<std::string> panel = fixture.LinesThatBegin("book: the panel: ");
    const std::vector<std::string> pictures = fixture.LinesThatBegin("book: 1 picture on the page, ");
    ASSERT_EQ(pages.size(), 2U) << fixture.AllLines();
    ASSERT_EQ(panel.size(), 2U) << fixture.AllLines();
    ASSERT_EQ(pictures.size(), 1U) << fixture.AllLines();
    if (panel[1].find(" (written ahead in ") != std::string::npos) {
      depths.insert("written");
    } else if (pictures[0].find(" (made ahead in ") != std::string::npos) {
      depths.insert("made");
    } else if (pages[1].find(" (drawn ahead in ") != std::string::npos) {
      depths.insert("drawn");
    } else if (pages[1].find(" (laid out ahead in ") != std::string::npos) {
      depths.insert("set");
    }
  }
  EXPECT_EQ(depths, (std::set<std::string>{"drawn", "made", "set", "written"}));
}

TEST(BookViewer, LogsThePicturesOfAPageDrawnAheadWhenItUsesThePageAndNotWhenItDiscardsIt) {
  Fixture fixture;
  fixture.drawAhead = true;
  ASSERT_TRUE(PutWithAPictureAfter(fixture, {Short(1)}));
  fixture.Start();
  fixture.Settle();
  // The viewer draws the page after ahead, picture included, and logs nothing
  // about it. It logs nothing either when it abandons that page for the chapter
  // after, and on the way back.
  EXPECT_TRUE(fixture.LinesThatBegin("book: picture ").empty()) << fixture.AllLines();
  fixture.Go(Button::kRight);
  EXPECT_EQ(fixture.Where(), "chapter 2 at 0+0");
  fixture.Go(Button::kLeft);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
  EXPECT_TRUE(fixture.LinesThatBegin("book: picture ").empty()) << fixture.AllLines();
  // Once the viewer uses the page, it logs the picture before the page's own
  // line, as it logs a page's pictures made after the press.
  fixture.Go(Button::kDown);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 9+0");
  EXPECT_EQ(PictureTop(fixture, 24, 40, 30), 24);
  const std::vector<std::string> lines = fixture.Lines();
  const auto at = [&lines](const std::string& begins) {
    return std::ranges::find_if(lines, [&begins](const std::string& line) { return line.starts_with(begins); }) -
           lines.begin();
  };
  EXPECT_EQ(fixture.LinesThatBegin("book: picture 1 of 1, 40x30: ").size(), 1U) << fixture.AllLines();
  EXPECT_EQ(fixture.LinesThatBegin("book: 1 picture on the page, ready in 0 ms (made ahead in ").size(), 1U)
      << fixture.AllLines();
  EXPECT_LT(at("book: picture 1 of 1, "), at("book: chapter 1 at 9+0")) << fixture.AllLines();
}

TEST(BookViewer, MakesThePicturesAmongTheWordsOfAPageDrawnAheadBeforeItShowsThePage) {
  Fixture fixture;
  fixture.drawAhead = true;
  // The page after begins with a picture among the words, which the page's own
  // pictures hold; it has no other picture.
  BookChapter chapter = Short(9);
  BookBlock block;
  block.pieces = {BookText("xx"), BookPicture(0, 8, 8), BookText("xx")};
  chapter.blocks.push_back(block);
  for (int paragraph = 0; paragraph < 16; ++paragraph) {
    chapter.blocks.push_back(BookParagraph("xx"));
  }
  const std::vector<PictureFile> files = {{.name = "OEBPS/a.png", .bytes = LevelsPng(15, 15)}};
  ASSERT_TRUE(
      bn::test::PutPictureBook(fixture.storage, "/books/book.epub", Fixture::BundleOf("book"), files, {chapter}));
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kDown);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 9+0");
  // After the two letters of 15, on the baseline 26 below the line's top.
  EXPECT_EQ(PictureTop(fixture, 24 + 30, 15, 15), 24 + 26 - 15) << fixture.AllLines();
  EXPECT_EQ(fixture.LinesThatBegin("book: 1 picture on the page, ready in 0 ms (made ahead in ").size(), 1U)
      << fixture.AllLines();
}

TEST(BookViewer, LogsThatAPageWasDrawnAheadOnlyForThePageItDrewAhead) {
  // Down, and Down again at once, after more and more turns of the work ahead.
  // The page after the page after was not drawn ahead, whether the viewer
  // showed the page after first or gave it up for that page while drawing it.
  std::size_t givenUp = 0;
  for (int turns = 0; turns < 150; turns += 3) {
    Fixture fixture;
    fixture.drawAhead = true;
    fixture.Book("book", {Short(60)});
    fixture.Start();
    fixture.TickUntilShown();
    fixture.clock.step = 2000;
    for (int turn = 0; turn < turns; ++turn) {
      fixture.display.busy = false;
      fixture.viewer->Tick();
    }
    fixture.Press(Button::kDown);
    fixture.viewer->Tick();
    fixture.Press(Button::kDown);
    fixture.clock.step = 10;
    fixture.Settle();
    EXPECT_EQ(fixture.Where(), "chapter 1 at 18+0") << turns;
    const std::vector<std::string> pages = fixture.LinesThatBegin("book: chapter 1 at ");
    ASSERT_FALSE(pages.empty());
    EXPECT_EQ(pages.back().find(" (drawn ahead in "), std::string::npos) << turns << ": " << pages.back();
    givenUp += pages.size() == 2 ? 1 : 0;
  }
  EXPECT_GT(givenUp, 0U);
}

TEST(BookViewer, StopsWritingThePageAfterAheadAtOnceWhenAPressRequestsAnotherPage) {
  // Counts the bands written from call `from` onward, before the next refresh.
  const auto writtenBefore = [](const Fixture& fixture, std::size_t from) {
    std::size_t count = 0;
    for (std::size_t i = from; i < fixture.display.calls.size() && fixture.display.calls[i].op != Op::kRefresh; ++i) {
      count += fixture.display.calls[i].op == Op::kWrite ? 1 : 0;
    }
    return count;
  };
  // Up from the second page, with nothing written ahead.
  Fixture plain;
  plain.Book("book", {Short(30)});
  plain.Start();
  plain.Settle();
  plain.Go(Button::kDown);
  const std::size_t plainFrom = plain.display.calls.size();
  plain.Go(Button::kUp);
  ASSERT_EQ(plain.Where(), "chapter 1 at 0+0");
  const std::size_t wanted = writtenBefore(plain, plainFrom);
  ASSERT_GT(wanted, 2U);

  // Up while the panel writes ahead the page after the second, with a band or
  // two of it written. The panel writes no more of it, and writes and shows the
  // first page as it does with nothing written ahead.
  Fixture fixture;
  fixture.drawAhead = true;
  fixture.Book("book", {Short(30)});
  fixture.Start();
  fixture.Settle();
  fixture.Press(Button::kDown);
  fixture.TickUntilShown();
  ASSERT_EQ(fixture.Where(), "chapter 1 at 9+0");
  fixture.clock.step = 30000;
  const std::size_t written = fixture.display.Count(Op::kWrite);
  for (int turn = 0; turn < 1000 && fixture.display.Count(Op::kWrite) == written; ++turn) {
    fixture.display.busy = false;
    fixture.viewer->Tick();
  }
  ASSERT_GT(fixture.display.Count(Op::kWrite), written);
  ASSERT_LT(fixture.display.Count(Op::kWrite), written + wanted);
  const std::size_t from = fixture.display.calls.size();
  fixture.Press(Button::kUp);
  fixture.clock.step = 10;
  fixture.Settle();
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
  EXPECT_TRUE(fixture.display.shownLevels == plain.display.shownLevels);
  // The panel may write one band more of it in the turn in which the viewer
  // handles the press.
  EXPECT_GE(writtenBefore(fixture, from), wanted);
  EXPECT_LE(writtenBefore(fixture, from), wanted + 1);
}

TEST(BookViewer, WritesThePageAfterOnceWhenDownComesWhileThePanelWritesItAhead) {
  // Counts the bands written from call `from` onward, before the next refresh.
  const auto writtenBefore = [](const Fixture& fixture, std::size_t from) {
    std::size_t count = 0;
    for (std::size_t i = from; i < fixture.display.calls.size() && fixture.display.calls[i].op != Op::kRefresh; ++i) {
      count += fixture.display.calls[i].op == Op::kWrite ? 1 : 0;
    }
    return count;
  };
  // Down from the second page, with nothing drawn ahead.
  Fixture plain;
  plain.Book("book", {Short(30)});
  plain.Start();
  plain.Settle();
  plain.Go(Button::kDown);
  const std::size_t plainFrom = plain.display.calls.size();
  plain.Go(Button::kDown);
  ASSERT_EQ(plain.Where(), "chapter 1 at 18+0");
  const std::size_t wanted = writtenBefore(plain, plainFrom);
  ASSERT_GT(wanted, 2U);

  // Down while the panel writes ahead the page after the second, with a band or
  // two of it written. The panel writes the rest of that page, and each band
  // of it once.
  Fixture fixture;
  fixture.drawAhead = true;
  fixture.Book("book", {Short(30)});
  fixture.Start();
  fixture.Settle();
  fixture.Press(Button::kDown);
  fixture.TickUntilShown();
  ASSERT_EQ(fixture.Where(), "chapter 1 at 9+0");
  fixture.clock.step = 30000;
  const std::size_t from = fixture.display.calls.size();
  const std::size_t written = fixture.display.Count(Op::kWrite);
  for (int turn = 0; turn < 1000 && fixture.display.Count(Op::kWrite) == written; ++turn) {
    fixture.display.busy = false;
    fixture.viewer->Tick();
  }
  ASSERT_GT(fixture.display.Count(Op::kWrite), written);
  ASSERT_LT(fixture.display.Count(Op::kWrite), written + wanted);
  fixture.Press(Button::kDown);
  fixture.clock.step = 10;
  fixture.Settle();
  EXPECT_EQ(fixture.Where(), "chapter 1 at 18+0");
  EXPECT_TRUE(fixture.display.shownLevels == plain.display.shownLevels);
  EXPECT_EQ(writtenBefore(fixture, from), wanted);
  const std::vector<std::string> panel = fixture.LinesThatBegin("book: the panel: ");
  ASSERT_EQ(panel.size(), 3U) << fixture.AllLines();
  EXPECT_NE(panel[2].find(" (written ahead in "), std::string::npos) << panel[2];
  EXPECT_NE(panel[2].find(", fast refresh "), std::string::npos) << panel[2];
}

TEST(BookViewer, LaysOutThePageBeforeAheadSoThatUpOnlyDrawsAndWritesIt) {
  Fixture fixture;
  fixture.drawAhead = true;
  fixture.Book("book", {Short(9), EndsEarly()});
  fixture.Start();
  fixture.Settle();
  // Down into the second chapter and through three of its pages, then Up back
  // through them. Each page up was laid out ahead, as it was shown, except the
  // last page of the chapter before, which the viewer does not lay out ahead.
  for (int page = 0; page < 3; ++page) {
    fixture.Go(Button::kDown);
  }
  ASSERT_EQ(fixture.Where(), "chapter 2 at 13+0");
  fixture.Go(Button::kUp);
  EXPECT_EQ(fixture.Where(), "chapter 2 at 9+0");
  EXPECT_NE(fixture.LinesThatBegin("book: chapter 2 at 9+0").back().find(" (as it was shown) (laid out ahead in "),
            std::string::npos)
      << fixture.AllLines();
  fixture.Go(Button::kUp);
  EXPECT_EQ(fixture.Where(), "chapter 2 at 0+0");
  EXPECT_NE(fixture.LinesThatBegin("book: chapter 2 at 0+0").back().find(" (as it was shown) (laid out ahead in "),
            std::string::npos)
      << fixture.AllLines();
  fixture.Go(Button::kUp);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
  const std::string before = fixture.LinesThatBegin("book: chapter 1 at 0+0").back();
  EXPECT_NE(before.find(" (as it was shown)"), std::string::npos) << before;
  EXPECT_EQ(before.find(" (laid out ahead in "), std::string::npos) << before;
  // With the pages shown forgotten, as after a change of justification, the
  // viewer fills up the page up, and lays it out ahead too.
  fixture.Go(Button::kDown);
  fixture.Go(Button::kDown);
  ASSERT_EQ(fixture.Where(), "chapter 2 at 9+0");
  ASSERT_TRUE(fixture.ChooseText("Alignment", "Justified"));
  fixture.Settle();
  ASSERT_EQ(fixture.Where(), "chapter 2 at 9+0");
  fixture.Go(Button::kUp);
  const std::string filled = fixture.LinesThatBegin("book: chapter 2 at ").back();
  EXPECT_NE(filled.find(" (laid out ahead in "), std::string::npos) << filled;
  EXPECT_EQ(filled.find(" (as it was shown)"), std::string::npos) << filled;
  for (const std::string& line : fixture.Lines()) {
    EXPECT_LT(line.size(), bn::core::kMaxTextLength) << line;
  }
}

TEST(BookViewer, ShowsThePreviousPagesItLaysOutAheadAsItShowsThemLaidOutAfterThePress) {
  // The same presses, with drawing ahead, and so laying out the page before
  // ahead, and without: the same pages, and the same panel after each press,
  // grays included. The list of glyphs holds the page after once the viewer
  // draws it ahead.
  std::array<std::vector<std::string>, 2> where;
  std::array<std::vector<std::vector<std::uint8_t>>, 2> glass;
  for (std::size_t run = 0; run < 2; ++run) {
    Fixture fixture;
    fixture.drawAhead = run == 1;
    fixture.Book("book", {Short(9), EndsEarly(), Short(20)});
    fixture.Start();
    fixture.Settle();
    const auto keep = [&] {
      where[run].push_back(fixture.Where());
      glass[run].push_back(fixture.display.shownLevels);
    };
    keep();
    for (const Button button : {Button::kDown, Button::kDown, Button::kDown, Button::kDown, Button::kUp, Button::kUp,
                                Button::kDown, Button::kUp, Button::kUp, Button::kUp, Button::kRight, Button::kRight,
                                Button::kDown, Button::kUp, Button::kLeft, Button::kDown, Button::kDown, Button::kUp}) {
      fixture.Go(button);
      keep();
    }
    // The viewer forgets the pages shown, and fills up the pages up.
    ASSERT_TRUE(fixture.ChooseText("Size", "Small"));
    fixture.Settle();
    keep();
    for (const Button button : {Button::kDown, Button::kDown, Button::kUp, Button::kUp, Button::kUp}) {
      fixture.Go(button);
      keep();
    }
  }
  ASSERT_EQ(where[0].size(), where[1].size());
  for (std::size_t i = 0; i < where[0].size(); ++i) {
    EXPECT_EQ(where[1][i], where[0][i]) << "after press " << i;
    EXPECT_TRUE(glass[1][i] == glass[0][i]) << "after press " << i << ", at " << where[0][i];
  }
}

TEST(BookViewer, LaysOutThePageBeforeAheadOnlyWhereItReleasesNoFaceThePageAfterIsDrawnIn) {
  // Two pages of the serif at 30, and a page after them in its four styles
  // at both sizes: eight faces and the two fallback faces.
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
  BookChapter chapter = Short(18);
  chapter.blocks.push_back(large);
  chapter.blocks.push_back(small);
  // The same presses, with drawing ahead and without. Once the viewer has drawn
  // the page after the second ahead in its ten faces, laying out the page
  // before ahead would release them, so the viewer leaves that page until the
  // press. The page after then holds its ten faces when it is shown. On the
  // desktop, a released face stays readable, so the faces held would show the
  // mistake and the panel might not.
  std::array<std::vector<std::uint8_t>, 2> glass;
  std::array<std::string, 2> faces;
  for (std::size_t run = 0; run < 2; ++run) {
    Fixture fixture;
    fixture.drawAhead = run == 1;
    fixture.Book("book", {chapter});
    fixture.Start();
    fixture.Settle();
    fixture.Go(Button::kDown);
    ASSERT_EQ(fixture.Where(), "chapter 1 at 9+0");
    fixture.Go(Button::kDown);
    ASSERT_EQ(fixture.Where(), "chapter 1 at 18+0");
    glass[run] = fixture.display.shownLevels;
    for (const std::string& line : fixture.Lines()) {
      if (line.find(" faces held, ") != std::string::npos) {
        faces[run] = line;
      }
    }
    fixture.Go(Button::kUp);
    EXPECT_EQ(fixture.Where(), "chapter 1 at 9+0");
  }
  EXPECT_TRUE(glass[1] == glass[0]);
  EXPECT_EQ(faces[1], faces[0]);
}

TEST(BookViewer, ShowsThePageBeforeForAnUpPressedAtAnyStageOfLayingItOutAhead) {
  // The page Up shows, with nothing laid out ahead.
  Fixture plain;
  plain.Book("book", {Short(30)});
  plain.Start();
  plain.Settle();
  plain.Go(Button::kDown);
  plain.Go(Button::kUp);
  ASSERT_EQ(plain.Where(), "chapter 1 at 0+0");
  const std::vector<std::uint8_t> wanted = plain.display.shownLevels;
  // Up after more and more turns of the work ahead, on a clock slow enough to
  // spread the work over many turns: before the viewer begins the page before,
  // while it lays that page out, and once it has.
  std::set<std::string> depths;
  for (int turns = 0; turns < 150; turns += 3) {
    Fixture fixture;
    fixture.drawAhead = true;
    fixture.Book("book", {Short(30)});
    fixture.Start();
    fixture.Settle();
    fixture.Press(Button::kDown);
    fixture.TickUntilShown();
    fixture.clock.step = 2000;
    for (int turn = 0; turn < turns; ++turn) {
      fixture.display.busy = false;
      fixture.viewer->Tick();
    }
    fixture.clock.step = 10;
    fixture.Go(Button::kUp);
    EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0") << turns;
    EXPECT_TRUE(fixture.display.shownLevels == wanted) << "Up after " << turns << " turns";
    const std::string up = fixture.LinesThatBegin("book: chapter 1 at 0+0").back();
    depths.insert(up.find(" (laid out ahead in ") != std::string::npos ? "set" : "not set");
  }
  EXPECT_EQ(depths, (std::set<std::string>{"not set", "set"}));
}

TEST(BookViewer, WritesAheadThePageTheCadenceShowsByAHalfRefreshToo) {
  // The first page with a full refresh, the fourteen turned after it with fast
  // ones, the fifteenth with a half one, and the next with a fast one: first
  // with nothing drawn ahead, and then with every page after the first written
  // ahead. The panel shows the same after each press, whichever way it keeps
  // its planes.
  constexpr std::size_t kTurns = bn::ui::GlyphPanel::kHalfEvery + 1;
  for (const bn::hw::PlaneKeeping keeping : {bn::hw::PlaneKeeping::kSwapping, bn::hw::PlaneKeeping::kCopying}) {
    SCOPED_TRACE(int{std::to_underlying(keeping)});
    std::array<std::vector<std::vector<std::uint8_t>>, 2> glass;
    for (std::size_t run = 0; run < 2; ++run) {
      Fixture fixture;
      fixture.display.keeping = keeping;
      fixture.drawAhead = run == 1;
      fixture.Book("book", {Short(200)});
      fixture.Start();
      fixture.Settle();
      for (std::size_t turn = 1; turn <= kTurns; ++turn) {
        fixture.Go(Button::kDown);
        glass[run].push_back(fixture.display.shownLevels);
      }
      const std::vector<RefreshMode> modes = fixture.Refreshes();
      ASSERT_EQ(modes.size(), kTurns + 1);
      const std::vector<std::string> panel = fixture.LinesThatBegin("book: the panel: ");
      ASSERT_EQ(panel.size(), modes.size());
      for (std::size_t turn = 1; turn <= kTurns; ++turn) {
        EXPECT_EQ(modes[turn], turn == bn::ui::GlyphPanel::kHalfEvery ? RefreshMode::kHalf : RefreshMode::kFast)
            << turn;
        EXPECT_EQ(panel[turn].find("planes 0 ms (written ahead in ") != std::string::npos, run == 1) << panel[turn];
      }
    }
    for (std::size_t turn = 0; turn < kTurns; ++turn) {
      EXPECT_TRUE(glass[1][turn] == glass[0][turn]) << "after press " << turn + 1;
    }
  }
}

TEST(BookViewer, TurnsThePagesOfATourOnceThePageAfterIsDrawnAhead) {
  Fixture touring;
  touring.tour = true;
  touring.drawAhead = true;
  touring.Book("book", {Short(70)});
  touring.Start();
  touring.Settle();
  ASSERT_TRUE(touring.viewer->TourDone()) << touring.AllLines();
  // Six pages forward from the start and two back: the viewer drew the five
  // forward after the first ahead, and not the two back.
  const std::vector<std::string> pages = touring.LinesThatBegin("book: chapter 1 at ");
  ASSERT_EQ(pages.size(), 8U) << touring.AllLines();
  for (std::size_t page = 0; page < pages.size(); ++page) {
    const bool ahead = page >= 1 && page < 6;
    EXPECT_EQ(pages[page].find(" (drawn ahead in ") != std::string::npos, ahead) << pages[page];
  }
}

TEST(BookViewer, DrawsAheadInChaptersItImportsAsItReachesThemWithItsPageMemoryFreedForEach) {
  // The same presses, with drawing ahead and without, through chapters of three
  // pages each, which the viewer imports as the presses reach them: the same
  // pages, and the same panel after each press.
  std::array<std::vector<std::string>, 2> where;
  std::array<std::vector<std::vector<std::uint8_t>>, 2> glass;
  for (std::size_t run = 0; run < 2; ++run) {
    Fixture fixture;
    fixture.drawAhead = run == 1;
    fixture.giveUpMemory = true;
    fixture.EpubBook("book", "/books/book.epub", 3, 12);
    fixture.Start();
    fixture.Settle();
    const auto keep = [&] {
      where[run].push_back(fixture.Where());
      glass[run].push_back(fixture.display.shownLevels);
    };
    keep();
    for (const Button button : {Button::kDown, Button::kDown, Button::kDown, Button::kDown, Button::kUp, Button::kUp,
                                Button::kDown, Button::kDown, Button::kDown, Button::kDown}) {
      fixture.Go(button);
      keep();
    }
    EXPECT_EQ(fixture.viewer->ChaptersImported(), 3U) << fixture.AllLines();
    EXPECT_EQ(fixture.viewer->PagesGivenUp(), 3U) << fixture.AllLines();
    EXPECT_EQ(fixture.viewer->MemoryGivenUp(), 0U) << fixture.AllLines();
    const std::vector<std::string> pages = fixture.LinesThatBegin("book: chapter ");
    EXPECT_EQ(std::ranges::any_of(
                  pages, [](const std::string& line) { return line.find(" (drawn ahead in ") != std::string::npos; }),
              run == 1)
        << fixture.AllLines();
  }
  ASSERT_EQ(where[0].size(), where[1].size());
  for (std::size_t i = 0; i < where[0].size(); ++i) {
    EXPECT_EQ(where[1][i], where[0][i]) << "after press " << i;
    EXPECT_TRUE(glass[1][i] == glass[0][i]) << "after press " << i << ", at " << where[0][i];
  }
}

}  // namespace
