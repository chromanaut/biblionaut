#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "display_fakes.h"
#include "hw/plane_panel.h"
#include "reader/book_viewer.h"
#include "reader/menu_drawer.h"
#include "viewer_fixture.h"

// The presses and touches that the book viewer handles while it works, and its
// menu.

namespace {

using bn::core::Button;
using bn::core::InputEventKind;
using bn::core::RefreshMode;
using bn::reader::BookViewer;
using bn::test::FakeDisplay;
using bn::test::viewer::Fixture;
using bn::test::viewer::HeightIn;
using bn::test::viewer::kSerif;
using bn::test::viewer::Short;
using bn::test::viewer::SteppingClock;
using bn::test::viewer::TopOfLine;
using Op = FakeDisplay::Op;

TEST(BookViewer, AbandonsAPageBeingWrittenForAPressMadeMeanwhile) {
  Fixture fixture;
  fixture.Book("book", {Short(30)});
  fixture.Start();
  fixture.Settle();
  // One band to a turn: each reading of the clock advances it by a slice.
  fixture.clock.step = 30000;
  fixture.Press(Button::kDown);
  const std::size_t written = fixture.display.Count(Op::kWrite);
  for (int turn = 0; turn < 1000 && fixture.display.Count(Op::kWrite) == written; ++turn) {
    fixture.viewer->Tick();
  }
  ASSERT_GT(fixture.display.Count(Op::kWrite), written);
  ASSERT_EQ(fixture.display.Count(Op::kRefresh), 1U);
  fixture.Press(Button::kDown);
  fixture.Settle();
  // The second page was never shown.
  EXPECT_EQ(fixture.Where(), "chapter 1 at 18+0");
  EXPECT_EQ(fixture.viewer->Shown(), 2U);
  EXPECT_EQ(fixture.display.Count(Op::kRefresh), 2U);
  EXPECT_EQ(fixture.PagesSaid(), (std::vector<std::string>{"chapter 1 at 0+0", "chapter 1 at 18+0"}));
}

TEST(BookViewer, ShowsAgainAPageItAbandonedForAPressThatLedNowhere) {
  Fixture fixture;
  fixture.Book("book", {Short(12)});
  fixture.Start();
  fixture.Settle();
  fixture.clock.step = 30000;
  // Down to the last page, and Down again while the panel writes its rows.
  fixture.Press(Button::kDown);
  const std::size_t written = fixture.display.Count(Op::kWrite);
  for (int turn = 0; turn < 1000 && fixture.display.Count(Op::kWrite) == written; ++turn) {
    fixture.viewer->Tick();
  }
  ASSERT_EQ(fixture.display.Count(Op::kRefresh), 1U);
  fixture.Press(Button::kDown);
  fixture.Settle();
  EXPECT_EQ(fixture.Where(), "chapter 1 at 9+0");
  EXPECT_EQ(fixture.viewer->Shown(), 2U);
  EXPECT_EQ(fixture.viewer->Glyphs().size(), 6U);
  EXPECT_TRUE(fixture.Said("book: nothing after chapter 1 to show"));
  // The panel shows the last page's three lines, and no trace of the first
  // page's fourth line.
  EXPECT_EQ(fixture.display.LevelAt(24, static_cast<std::size_t>(TopOfLine(2))), 0);
  EXPECT_EQ(fixture.display.LevelAt(24, static_cast<std::size_t>(TopOfLine(3))), 3);
  // Down again, with the page on the panel, shows nothing again.
  fixture.clock.step = 10;
  fixture.Go(Button::kDown);
  EXPECT_EQ(fixture.viewer->Shown(), 2U);
  EXPECT_EQ(fixture.display.Count(Op::kRefresh), 2U);
}

TEST(BookViewer, ShowsAPageWhenTheOpenBookIsChosenAgainAndAPressGoesBackBeforeItsFirstPage) {
  for (int ticks = 0; ticks <= 40; ticks += 5) {
    Fixture fixture;
    fixture.Book("book", {Short(60)});
    fixture.Start();
    fixture.Settle();
    fixture.Go(Button::kDown);
    ASSERT_EQ(fixture.Where(), "chapter 1 at 9+0");
    // The Books list, with its mark on the open book.
    fixture.Go(Button::kConfirm);
    fixture.Go(Button::kUp);
    fixture.Go(Button::kConfirm);
    ASSERT_EQ(fixture.viewer->ShownMenuTitle(), "Books");
    const std::size_t shown = fixture.viewer->Shown();
    // The book chosen, then Down, and Up some turns later, before the book's
    // first page is on the panel.
    fixture.clock.step = 30000;
    fixture.Press(Button::kConfirm);
    fixture.Press(Button::kDown);
    for (int turn = 0; turn < ticks; ++turn) {
      fixture.viewer->Tick();
    }
    fixture.Press(Button::kUp);
    fixture.clock.step = 10;
    fixture.Settle();
    // The panel shows a page of the book, not the list.
    EXPECT_FALSE(fixture.viewer->MenuOpen()) << ticks;
    EXPECT_GT(fixture.viewer->Shown(), shown) << ticks << "\n" << fixture.AllLines();
  }
}

TEST(BookViewer, KeepsThePageShownWhenThePressAfterGoesTheOtherWay) {
  Fixture fixture;
  fixture.Book("book", {Short(30)});
  fixture.Start();
  fixture.Settle();
  // Down, and Up while the viewer draws that page: it shows nothing more.
  fixture.clock.step = 30000;
  fixture.Press(Button::kDown);
  fixture.viewer->Tick();
  fixture.Press(Button::kUp);
  fixture.clock.step = 10;
  fixture.Settle();
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
  EXPECT_EQ(fixture.viewer->Shown(), 1U);
  EXPECT_EQ(fixture.display.Count(Op::kRefresh), 1U);
  EXPECT_TRUE(fixture.Said("book: a press the other way abandons the pending page")) << fixture.AllLines();
  // And Up while the panel writes its rows: the same.
  fixture.Press(Button::kDown);
  fixture.TickUntilWritten();
  fixture.Press(Button::kUp);
  fixture.Settle();
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
  EXPECT_EQ(fixture.viewer->Shown(), 1U);
  EXPECT_EQ(fixture.display.Count(Op::kRefresh), 1U);
  // The viewer shows the page after when Down requests it again.
  fixture.Go(Button::kDown);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 9+0");
  EXPECT_EQ(fixture.viewer->Shown(), 2U);
  EXPECT_EQ(fixture.PagesSaid(), (std::vector<std::string>{"chapter 1 at 0+0", "chapter 1 at 9+0"}));
}

TEST(BookViewer, GoesToTheChapterAfterThePendingPageWhenItIsRequestedMeanwhile) {
  Fixture fixture;
  fixture.Book("book", {Short(30), Short(2)});
  fixture.Start();
  fixture.Settle();
  fixture.clock.step = 30000;
  fixture.Press(Button::kDown);
  fixture.viewer->Tick();
  fixture.Press(Button::kRight);
  fixture.clock.step = 10;
  fixture.Settle();
  EXPECT_EQ(fixture.Where(), "chapter 2 at 0+0");
  EXPECT_EQ(fixture.PagesSaid(), (std::vector<std::string>{"chapter 1 at 0+0", "chapter 2 at 0+0"}));
}

TEST(BookViewer, HandlesAChapterPressFromThePendingPageOnceThatPageIsLaidOut) {
  Fixture fixture;
  // Chapters of a page each.
  fixture.Book("book", {Short(9), Short(9), Short(9)});
  fixture.Start();
  fixture.Settle();
  // Down, to the first page of the second chapter, and Right while the viewer
  // looks for that page: the viewer goes to the chapter after that page's.
  fixture.clock.step = 30000;
  fixture.Press(Button::kDown);
  fixture.viewer->Tick();
  fixture.Press(Button::kRight);
  fixture.clock.step = 10;
  fixture.Settle();
  EXPECT_EQ(fixture.Where(), "chapter 3 at 0+0");
  EXPECT_EQ(fixture.PagesSaid(), (std::vector<std::string>{"chapter 1 at 0+0", "chapter 3 at 0+0"}));
}

TEST(BookViewer, HandlesEveryPressMadeDuringARefreshAndShowsOnlyThePageTheyLeadTo) {
  Fixture fixture;
  fixture.Book("book", {Short(60)});
  fixture.Start();
  fixture.Settle();
  // Down, and three more while the panel refreshes that page.
  fixture.Press(Button::kDown);
  fixture.TickUntilRefreshing();
  fixture.Press(Button::kDown);
  fixture.Press(Button::kDown);
  fixture.Press(Button::kDown);
  fixture.TickWhileBusy();
  fixture.Settle();
  EXPECT_EQ(fixture.Where(), "chapter 1 at 36+0");
  EXPECT_EQ(fixture.PagesSaid(),
            (std::vector<std::string>{"chapter 1 at 0+0", "chapter 1 at 9+0", "chapter 1 at 36+0"}));
  EXPECT_EQ(fixture.display.Count(Op::kRefresh), 3U);
}

TEST(BookViewer, ShowsNothingNewForDownAndUpPressedDuringARefresh) {
  Fixture fixture;
  fixture.Book("book", {Short(60)});
  fixture.Start();
  fixture.Settle();
  fixture.Press(Button::kDown);
  fixture.TickUntilRefreshing();
  fixture.Press(Button::kDown);
  fixture.Press(Button::kUp);
  fixture.TickWhileBusy();
  fixture.Settle();
  EXPECT_EQ(fixture.Where(), "chapter 1 at 9+0");
  EXPECT_EQ(fixture.PagesSaid(), (std::vector<std::string>{"chapter 1 at 0+0", "chapter 1 at 9+0"}));
  EXPECT_EQ(fixture.display.Count(Op::kRefresh), 2U);
  EXPECT_TRUE(fixture.Said("book: a press the other way abandons the pending page")) << fixture.AllLines();
}

TEST(BookViewer, ShowsTheLastPageItSkippedWhenThePressAfterGoesTheOtherWay) {
  Fixture fixture;
  fixture.Book("book", {Short(60)});
  fixture.Start();
  fixture.Settle();
  // Down, and then Down, Down and Up while the panel refreshes that page: the
  // viewer shows the page one on from it.
  fixture.Press(Button::kDown);
  fixture.TickUntilRefreshing();
  fixture.Press(Button::kDown);
  fixture.Press(Button::kDown);
  fixture.Press(Button::kUp);
  fixture.TickWhileBusy();
  fixture.Settle();
  EXPECT_EQ(fixture.Where(), "chapter 1 at 18+0");
  EXPECT_EQ(fixture.PagesSaid(),
            (std::vector<std::string>{"chapter 1 at 0+0", "chapter 1 at 9+0", "chapter 1 at 18+0"}));
  EXPECT_TRUE(fixture.Said(
      "book: a press the other way abandons the pending page, and the viewer returns to the last page skipped"))
      << fixture.AllLines();
  // And Up, Up and Down: the page one back from it, as it was shown.
  fixture.Press(Button::kDown);
  fixture.TickUntilRefreshing();
  fixture.Press(Button::kUp);
  fixture.Press(Button::kUp);
  fixture.Press(Button::kDown);
  fixture.TickWhileBusy();
  fixture.Settle();
  EXPECT_EQ(fixture.Where(), "chapter 1 at 18+0");
  EXPECT_NE(fixture.LinesThatBegin("book: chapter 1 at 18+0").back().find("(as it was shown)"), std::string::npos)
      << fixture.AllLines();
}

TEST(BookViewer, KeepsSixteenPressesWaitingAndSkipsFifteenPagesBeforeShowingOne) {
  Fixture fixture;
  fixture.Book("book", {Short(200)});
  fixture.Start();
  fixture.Settle();
  // Down, and 18 more while the panel refreshes that page. The first of them
  // requests a page, 16 wait, and the viewer drops the last.
  fixture.Press(Button::kDown);
  fixture.TickUntilRefreshing();
  for (int press = 0; press < 18; ++press) {
    fixture.Press(Button::kDown);
  }
  fixture.TickWhileBusy();
  fixture.Settle();
  EXPECT_EQ(fixture.LinesThatBegin("book: the viewer drops a press"),
            (std::vector<std::string>{"book: the viewer drops a press: 16 presses already wait"}));
  // The viewer went past 15 pages to the 16th, which it showed before it
  // handled the last press.
  EXPECT_EQ(fixture.Where(), "chapter 1 at 162+0");
  EXPECT_EQ(fixture.PagesSaid(), (std::vector<std::string>{"chapter 1 at 0+0", "chapter 1 at 9+0", "chapter 1 at 153+0",
                                                           "chapter 1 at 162+0"}));
}

TEST(BookViewer, HandlesEveryPressInTheMenuInOrderAndShowsTheMenuOnceAfterThem) {
  Fixture fixture;
  fixture.Book("book", {Short(12)});
  fixture.Start();
  fixture.Settle();
  // Confirm, and Down twice before the menu is on the panel.
  fixture.Press(Button::kConfirm);
  fixture.Press(Button::kDown);
  fixture.Press(Button::kDown);
  fixture.Settle();
  ASSERT_TRUE(fixture.viewer->MenuOpen());
  EXPECT_EQ(fixture.viewer->TheMenu().Mark(), 2U);
  EXPECT_EQ(fixture.LinesThatBegin("book: menu: "), (std::vector<std::string>{
                                                        "book: menu: Menu, 4 items, the mark on 1",
                                                        "book: menu: Menu, 4 items, the mark on 3",
                                                    }));
  // Back, then Down, closes the menu and shows the page after the one shown.
  fixture.Press(Button::kBack);
  fixture.Press(Button::kDown);
  fixture.Settle();
  EXPECT_FALSE(fixture.viewer->MenuOpen());
  EXPECT_EQ(fixture.Where(), "chapter 1 at 9+0");
}

TEST(BookViewer, TurnsAPageOrOpensTheMenuWhereATouchLandsOnThePage) {
  Fixture fixture;
  fixture.Book("book", {Short(12)});
  fixture.Start();
  fixture.Settle();
  fixture.Touch(900, 100);  // The right of the page: the next page.
  // The finger slides to the left third, and to the middle, and lifts
  // there: only where it landed counts.
  fixture.Touch(100, 500, InputEventKind::kTouchMove);
  fixture.Touch(500, 500, InputEventKind::kTouchMove);
  fixture.Touch(500, 500, InputEventKind::kTouchLift);
  fixture.Settle();
  EXPECT_EQ(fixture.Where(), "chapter 1 at 9+0");
  EXPECT_FALSE(fixture.viewer->MenuOpen());
  fixture.Touch(100, 500);  // The left third: the page before.
  fixture.Settle();
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
  fixture.Touch(500, 900);  // The middle third across, but below the middle: the next page.
  fixture.Settle();
  EXPECT_EQ(fixture.Where(), "chapter 1 at 9+0");
  // The top left corner: on the top edge, a touch acts once the finger lifts.
  fixture.Touch(0, 0);
  fixture.Touch(0, 0, InputEventKind::kTouchLift);
  fixture.Settle();
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
  fixture.Touch(500, 500);  // The middle: the menu, drawn for touch.
  fixture.Settle();
  ASSERT_TRUE(fixture.viewer->MenuOpen());
  EXPECT_TRUE(fixture.viewer->ShownMenuSpots().back);
}

TEST(BookViewer, OpensTheMenuOnceAFingerSwipesDownFromTheTopOfThePage) {
  Fixture fixture;
  fixture.Book("book", {Short(12)});
  fixture.Start();
  fixture.Settle();
  // The finger lands on the top edge, on the right, where a touch shows the
  // next page, and slides down less than a swipe's length: nothing yet.
  const std::uint16_t top = bn::reader::kSwipeEdge / 2;
  fixture.Touch(900, top);
  fixture.Touch(910, top + (bn::reader::kSwipeLength / 2), InputEventKind::kTouchMove);
  fixture.Settle();
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
  EXPECT_FALSE(fixture.viewer->MenuOpen());
  // Once it has slid a swipe's length, the menu opens, drawn for touch,
  // before the finger lifts; its further moves and its lift do nothing more.
  fixture.Touch(920, top + bn::reader::kSwipeLength, InputEventKind::kTouchMove);
  fixture.Settle();
  ASSERT_TRUE(fixture.viewer->MenuOpen());
  EXPECT_EQ(fixture.viewer->ShownMenuTitle(), "Menu");
  EXPECT_TRUE(fixture.viewer->ShownMenuSpots().back);
  fixture.Touch(500, 600, InputEventKind::kTouchMove);
  fixture.Touch(500, 600, InputEventKind::kTouchLift);
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->ShownMenuTitle(), "Menu");
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
  EXPECT_TRUE(fixture.Said("book: a swipe down from 900/50 on the page: menu")) << fixture.AllLines();
}

TEST(BookViewer, TakesAFingerOnTheTopEdgeThatDoesNotSwipeDownAsATouchWhereItLanded) {
  Fixture fixture;
  fixture.Book("book", {Short(12)});
  fixture.Start();
  fixture.Settle();
  // A tap on the top edge, on the right: the next page, once it lifts.
  fixture.Touch(900, 20);
  fixture.Settle();
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
  fixture.Touch(900, 20, InputEventKind::kTouchLift);
  fixture.Settle();
  EXPECT_EQ(fixture.Where(), "chapter 1 at 9+0");
  // A finger that slides further across than down, from the left: the page
  // before, where it landed.
  fixture.Touch(100, 20);
  fixture.Touch(400, 20 + bn::reader::kSwipeLength, InputEventKind::kTouchMove);
  fixture.Touch(400, 20 + bn::reader::kSwipeLength, InputEventKind::kTouchLift);
  fixture.Settle();
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
  EXPECT_FALSE(fixture.viewer->MenuOpen());
  // A finger whose lift the panel never reported is a touch when the next
  // one lands: the next page, and then the menu from the middle.
  fixture.Touch(900, 20);
  fixture.Touch(500, 500);
  fixture.Settle();
  EXPECT_EQ(fixture.Where(), "chapter 1 at 9+0");
  EXPECT_TRUE(fixture.viewer->MenuOpen());
}

TEST(BookViewer, DoesNothingWithASwipeThatReachesTheMenuThatASwipeBeforeItOpened) {
  Fixture fixture;
  fixture.Book("book", {Short(12)});
  fixture.Start();
  fixture.Settle();
  // Two swipes down before the panel shows the menu: the second from the top
  // right, where Back stands in the menu's title bar.
  const auto swipe = [&fixture](std::uint16_t across) {
    const std::uint16_t top = 20;
    fixture.Touch(across, top);
    fixture.Touch(across, top + bn::reader::kSwipeLength, InputEventKind::kTouchMove);
    fixture.Touch(across, top + bn::reader::kSwipeLength, InputEventKind::kTouchLift);
  };
  swipe(500);
  swipe(990);
  fixture.Settle();
  // The first opened the menu, and the second leaves it open.
  ASSERT_TRUE(fixture.viewer->MenuOpen()) << fixture.AllLines();
  EXPECT_EQ(fixture.viewer->ShownMenuTitle(), "Menu");
  EXPECT_TRUE(fixture.Said("book: a swipe down from 500/20 on the page: menu")) << fixture.AllLines();
  EXPECT_TRUE(fixture.Said("book: a swipe down from 990/20 in the menu: nothing")) << fixture.AllLines();
  EXPECT_FALSE(fixture.Said("book: the menu is closed")) << fixture.AllLines();
}

TEST(BookViewer, DrawsTheMenuForATouchScreenOnlyOnceATouchHasCome) {
  Fixture fixture;
  fixture.Book("book", {Short(12)});
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kConfirm);
  ASSERT_TRUE(fixture.viewer->MenuOpen());
  EXPECT_FALSE(fixture.viewer->ShownMenuSpots().back);
  // A touch on the first item opens its list, drawn with Back.
  fixture.TouchItem(0);
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->ShownMenuTitle(), "Font");
  EXPECT_TRUE(fixture.viewer->ShownMenuSpots().back);
}

TEST(BookViewer, ChoosesWhatATouchLandsOnInTheMenuThePanelShows) {
  Fixture fixture;
  fixture.Book("book", {Short(12)});
  fixture.Start();
  fixture.Settle();
  // The middle of the page opens the menu.
  fixture.Touch(500, 500);
  fixture.Settle();
  ASSERT_TRUE(fixture.viewer->MenuOpen());
  // A touch on the first item opens the list of fonts. A touch made at once
  // on the second row waits until the panel shows that list, and then lands
  // on its second item, which opens the list of typefaces.
  fixture.TouchItem(0);
  fixture.TouchItem(1);
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->ShownMenuTitle(), "Typeface");
  // Back, twice before the panel shows the first: up to the list of fonts,
  // and then up to the top.
  fixture.TouchBack();
  fixture.TouchBack();
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->ShownMenuTitle(), "Menu");
  // Back from the top closes the menu and shows the page again.
  fixture.TouchBack();
  fixture.Settle();
  EXPECT_FALSE(fixture.viewer->MenuOpen());
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
}

TEST(BookViewer, KeepsTheSizeATouchChoseWhenAnotherTouchLandsBeforeThePanelShowsTheListInIt) {
  Fixture fixture;
  fixture.Book("book", {Short(12)});
  fixture.Start();
  fixture.Settle();
  ASSERT_TRUE(fixture.Choose({"Font", "Size", "Small"}, true));
  ASSERT_EQ(fixture.viewer->Size(), 20);
  // Large, twice before the panel shows the list at that size. There the rows
  // are taller, and Small is where the finger landed the second time.
  const bn::reader::MenuDrawer::Spots small = fixture.viewer->ShownMenuSpots();
  const std::int32_t large = small.rowsTop + small.pitch + (small.pitch / 2);
  fixture.TouchAt(fixture.viewer->PageWidth() / 2, large);
  fixture.TouchAt(fixture.viewer->PageWidth() / 2, large);
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->ShownMenuTitle(), "Size");
  EXPECT_EQ(fixture.viewer->ShownMenuSpots().At(0, large).index, 0U);
  EXPECT_EQ(fixture.viewer->Size(), 30) << fixture.AllLines();
  EXPECT_TRUE(fixture.Said("in the menu: nothing")) << fixture.AllLines();

  // The same with the second touch made while the panel refreshes.
  fixture.TouchItem(0);
  fixture.Settle();
  ASSERT_EQ(fixture.viewer->Size(), 20);
  fixture.TouchAt(fixture.viewer->PageWidth() / 2, large);
  fixture.TickUntilRefreshing();
  fixture.TickWhileBusy();
  fixture.TouchAt(fixture.viewer->PageWidth() / 2, large);
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->Size(), 30) << fixture.AllLines();

  // Once the panel has shown the list, a touch chooses the size it lands on.
  fixture.TouchItem(0);
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->Size(), 20);
}

TEST(BookViewer, HasNoWorkWaitingWhileAPressInTheMenuWaitsForThePanelToShowTheMenu) {
  Fixture fixture;
  fixture.Book("book", {Short(12)});
  fixture.Start();
  fixture.Settle();
  // Confirm, and Down while the panel refreshes to show the menu. The press
  // waits for the panel to finish, and the turns until then have nothing to
  // do, so the loop pauses between them.
  fixture.Press(Button::kConfirm);
  fixture.TickUntilRefreshing();
  ASSERT_TRUE(fixture.viewer->MenuOpen());
  fixture.Press(Button::kDown);
  fixture.TickWhileBusy();
  EXPECT_FALSE(fixture.viewer->WorkWaiting());
  // Once the panel has finished with the menu, the press is work for the next
  // turn, which moves the mark.
  for (int turn = 0; turn < 1000 && (fixture.planes.Busy() || fixture.planes.Holding()); ++turn) {
    fixture.display.busy = false;
    fixture.viewer->Tick();
  }
  EXPECT_EQ(fixture.viewer->TheMenu().Mark(), 0U);
  EXPECT_TRUE(fixture.viewer->WorkWaiting());
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->TheMenu().Mark(), 1U);
  EXPECT_EQ(fixture.LinesThatBegin("book: menu: "), (std::vector<std::string>{
                                                        "book: menu: Menu, 4 items, the mark on 1",
                                                        "book: menu: Menu, 4 items, the mark on 2",
                                                    }));
}

TEST(BookViewer, ShowsTheSkippedPageWhenAPressTheOtherWayCancelsTheImportOfTheChapterAfterIt) {
  Fixture fixture;
  // Chapters of a page each, the third not imported.
  fixture.EpubBook("book", "/books/book.epub", 3, 5, {0, 1});
  fixture.Start();
  fixture.Settle();
  ASSERT_EQ(fixture.Where(), "chapter 1 at 0+0");
  // Down, and Down again while the viewer looks for that page, so that the
  // viewer imports the third chapter.
  fixture.clock.step = 100'000;
  fixture.Press(Button::kDown);
  fixture.viewer->Tick();
  fixture.Press(Button::kDown);
  for (int turn = 0; turn < 1000 && fixture.viewer->ImportTitle().empty(); ++turn) {
    fixture.viewer->Tick();
  }
  ASSERT_TRUE(fixture.viewer->Importing()) << fixture.AllLines();
  // Up cancels the import, and the viewer shows the page gone past.
  fixture.Press(Button::kUp);
  fixture.clock.step = SteppingClock{}.step;
  fixture.Settle();
  EXPECT_FALSE(fixture.viewer->Importing());
  EXPECT_TRUE(fixture.Said("book: a press the other way cancels the chapter's import"));
  EXPECT_EQ(fixture.viewer->ChaptersImported(), 0U);
  EXPECT_EQ(fixture.Where(), "chapter 2 at 0+0");
}

TEST(BookViewer, OpensTheMenuRequestedWhileABooksFirstPageIsPendingOnceThatPageIsShown) {
  Fixture fixture;
  fixture.Book("a", {Short(12)});
  fixture.Book("b", {Short(12)});
  fixture.Start();
  fixture.viewer->Tick();
  fixture.Press(Button::kConfirm);
  fixture.Settle();
  EXPECT_TRUE(fixture.viewer->MenuOpen());
  EXPECT_EQ(fixture.viewer->Shown(), 1U);
  const std::vector<std::string> lines = fixture.Lines();
  const auto page = std::find_if(lines.begin(), lines.end(),
                                 [](const std::string& line) { return line.starts_with("book: chapter 1 at 0+0"); });
  const auto menu = std::find(lines.begin(), lines.end(), "book: menu: Menu, 4 items, the mark on 1");
  ASSERT_NE(page, lines.end()) << fixture.AllLines();
  ASSERT_NE(menu, lines.end()) << fixture.AllLines();
  EXPECT_LT(page, menu);
  // When the menu closes, the viewer shows the page again with a fast refresh.
  fixture.Go(Button::kBack);
  EXPECT_FALSE(fixture.viewer->MenuOpen());
  EXPECT_EQ(fixture.viewer->Book(), 0U);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
  EXPECT_EQ(fixture.viewer->Shown(), 2U);
}

// ---- The menu ----

TEST(BookViewer, ShowsTheMenuAsASeparatePageAndThePageAgainWhenTheMenuCloses) {
  Fixture fixture;
  fixture.Book("book", {Short(30)});
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kDown);
  ASSERT_EQ(fixture.Where(), "chapter 1 at 9+0");
  const std::size_t glyphs = fixture.viewer->Glyphs().size();

  // The top list: its title and one item to a line, shown with a fast refresh.
  fixture.Go(Button::kConfirm);
  ASSERT_TRUE(fixture.viewer->MenuOpen());
  EXPECT_EQ(fixture.viewer->ShownMenuTitle(), "Menu");
  ASSERT_EQ(fixture.viewer->ShownMenuCount(), 4U);
  EXPECT_EQ(fixture.viewer->ShownMenuLabel(0), "Font: serif, large");
  EXPECT_EQ(fixture.viewer->ShownMenuLabel(1), "Alignment: left");
  EXPECT_EQ(fixture.viewer->ShownMenuLabel(2), "Sleep screen: the cover");
  EXPECT_EQ(fixture.viewer->ShownMenuLabel(3), "Books");
  EXPECT_TRUE(fixture.Said("book: menu: Menu, 4 items, the mark on 1"));
  EXPECT_EQ(fixture.Refreshes().back(), RefreshMode::kFast);
  // The panel shows its title and items, and not the page's text: five lines of
  // glyphs, the title's the highest and each item's further in.
  const std::span<const BookViewer::Placed> menu = fixture.viewer->Glyphs();
  ASSERT_FALSE(menu.empty());
  std::vector<int> tops;
  for (const BookViewer::Placed& glyph : menu) {
    if (glyph.height == HeightIn(kSerif, 30)) {
      tops.push_back(glyph.y);
    }
  }
  std::sort(tops.begin(), tops.end());
  tops.erase(std::unique(tops.begin(), tops.end()), tops.end());
  EXPECT_EQ(tops.size(), 5U);

  // Down moves the mark, and the viewer shows the menu again with the mark
  // there. A list inside opens at the option in force, and back leaves it.
  fixture.Go(Button::kDown);
  EXPECT_EQ(fixture.viewer->TheMenu().Mark(), 1U);
  EXPECT_TRUE(fixture.Said("book: menu: Menu, 4 items, the mark on 2"));
  fixture.Go(Button::kConfirm);
  EXPECT_EQ(fixture.viewer->ShownMenuTitle(), "Alignment");
  EXPECT_EQ(fixture.viewer->TheMenu().Mark(), 0U);
  fixture.Go(Button::kLeft);
  EXPECT_EQ(fixture.viewer->ShownMenuTitle(), "Menu");
  EXPECT_EQ(fixture.viewer->Shown(), 2U);

  // Closing the menu from the top list shows the page shown before it,
  // unchanged, again with a fast refresh.
  fixture.Go(Button::kBack);
  EXPECT_FALSE(fixture.viewer->MenuOpen());
  EXPECT_TRUE(fixture.Said("book: the menu is closed"));
  EXPECT_EQ(fixture.Where(), "chapter 1 at 9+0");
  EXPECT_EQ(fixture.viewer->Glyphs().size(), glyphs);
  EXPECT_EQ(fixture.viewer->Shown(), 3U);
  EXPECT_EQ(fixture.Refreshes().back(), RefreshMode::kFast);
  // And the buttons act on the page again.
  fixture.Go(Button::kDown);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 18+0");
}

TEST(BookViewer, NamesEachBookInTheBooksListWithoutTheEndingOfItsFile) {
  Fixture fixture;
  fixture.Book("alice", {Short(1)});
  fixture.Book("plain", {Short(1)});
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kConfirm);
  fixture.Go(Button::kUp);  // Books.
  fixture.Go(Button::kConfirm);
  ASSERT_EQ(fixture.viewer->ShownMenuTitle(), "Books");
  ASSERT_EQ(fixture.viewer->ShownMenuCount(), 2U);
  EXPECT_EQ(fixture.viewer->ShownMenuLabel(0), "alice");
  EXPECT_EQ(fixture.viewer->ShownMenuLabel(1), "plain");
  // The second book still opens when it is chosen.
  fixture.Go(Button::kDown);
  fixture.Go(Button::kConfirm);
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->Book(), 1U);
}

TEST(BookViewer, ShowsAListLongerThanThePageAPageOfItsItemsAtATime) {
  Fixture fixture;
  for (int book = 0; book < 40; ++book) {
    fixture.Book("book-" + std::to_string(100 + book), {Short(1)});
  }
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kConfirm);
  fixture.Go(Button::kUp);  // Books.
  fixture.Go(Button::kConfirm);
  ASSERT_EQ(fixture.viewer->ShownMenuTitle(), "Books");
  ASSERT_EQ(fixture.viewer->ShownMenuCount(), 40U);
  EXPECT_EQ(fixture.viewer->TheMenu().Mark(), 0U);  // The book open.
  // Fewer lines than forty, the first page of them: the title's line and as
  // many names as there is room for, each of eight letters.
  const std::span<const BookViewer::Placed> shown = fixture.viewer->Glyphs();
  std::vector<int> tops;
  for (const BookViewer::Placed& glyph : shown) {
    if (glyph.height == HeightIn(kSerif, 30)) {
      tops.push_back(glyph.y);
    }
  }
  std::sort(tops.begin(), tops.end());
  tops.erase(std::unique(tops.begin(), tops.end()), tops.end());
  ASSERT_GT(tops.size(), 2U);
  EXPECT_LT(tops.size(), 41U);
  // Up, around to the last book, shows the last page of them.
  fixture.Go(Button::kUp);
  EXPECT_EQ(fixture.viewer->TheMenu().Mark(), 39U);
  EXPECT_TRUE(fixture.Said("book: menu: Books, 40 items, the mark on 40"));
  EXPECT_EQ(fixture.viewer->TheMenu().FirstShown(tops.size() - 1), 39U - (39U % (tops.size() - 1)));
  // Choosing the last book opens it and closes the menu.
  fixture.Go(Button::kConfirm);
  EXPECT_FALSE(fixture.viewer->MenuOpen());
  EXPECT_EQ(fixture.viewer->Book(), 39U);
}

TEST(BookViewer, IgnoresAReleasedOrHeldButtonAndBackOnAPage) {
  Fixture fixture;
  fixture.Book("a", {Short(1)});
  fixture.Book("b", {Short(1)});
  fixture.Start();
  fixture.Settle();
  // The person releases a button that was held down before the viewer started.
  fixture.Send(Button::kConfirm, InputEventKind::kRelease);
  fixture.Send(Button::kDown, InputEventKind::kHold);
  fixture.Settle();
  // And back on a page has nowhere to go back to.
  fixture.Go(Button::kBack);
  EXPECT_FALSE(fixture.viewer->MenuOpen());
  EXPECT_EQ(fixture.viewer->Book(), 0U);
  EXPECT_EQ(fixture.viewer->Shown(), 1U);
  EXPECT_EQ(fixture.display.Count(Op::kRefresh), 1U);
}

}  // namespace
