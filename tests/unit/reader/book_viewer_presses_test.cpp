#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "bundle_builder.h"
#include "core/storage.h"
#include "display_fakes.h"
#include "hw/refresh_policy.h"
#include "reader/book_viewer.h"
#include "settings/reader_settings.h"
#include "test_books.h"
#include "ui/menu_drawer.h"
#include "viewer_fixture.h"

// The presses and touches that the viewer handles while it works, and its menu.

namespace {

using bn::core::Button;
using bn::core::InputEventKind;
using bn::core::RefreshMode;
using bn::reader::BookViewer;
using bn::test::FakeDisplay;
using bn::test::viewer::Fixture;
using bn::test::viewer::HeightIn;
using bn::test::viewer::kSans;
using bn::test::viewer::Short;
using bn::test::viewer::SteppingClock;
using bn::test::viewer::TopOfLine;
using Op = FakeDisplay::Op;

TEST(BookViewer, AbandonsAPageBeingWrittenForAPressMadeMeanwhile) {
  Fixture fixture;
  fixture.Book("book", {Short(30)});
  fixture.Start();
  fixture.Settle();
  // Each reading of the clock advances it by a slice, so the viewer writes one
  // band in each turn.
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
  // The panel never showed the second page.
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
  // Press Down to the last page, and press it again while the viewer writes
  // that page to the panel.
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
  // Down on the shown last page shows that the book has ended.
  fixture.clock.step = 10;
  fixture.Go(Button::kDown);
  EXPECT_TRUE(fixture.viewer->MenuOpen());
  EXPECT_EQ(fixture.viewer->Shown(), 2U);
  EXPECT_EQ(fixture.display.Count(Op::kRefresh), 3U);
}

TEST(BookViewer, ShowsAPageWhenTheOpenBookIsChosenAgainAndAPressGoesBackBeforeItsFirstPage) {
  for (int ticks = 0; ticks <= 40; ticks += 5) {
    Fixture fixture;
    fixture.Book("book", {Short(60)});
    fixture.Start();
    fixture.Settle();
    fixture.Go(Button::kDown);
    ASSERT_EQ(fixture.Where(), "chapter 1 at 9+0");
    // Open the library, whose mark is on the open book.
    fixture.Go(Button::kBack);
    ASSERT_NE(fixture.switcher->Library(), nullptr);
    const std::size_t shown = fixture.viewer->Shown();
    // Choose the book and press Down. Press Up some turns later, before the
    // panel shows the book's first page.
    fixture.clock.step = 30000;
    fixture.Press(Button::kConfirm);
    fixture.Press(Button::kDown);
    for (int turn = 0; turn < ticks; ++turn) {
      fixture.switcher->Tick();
    }
    fixture.Press(Button::kUp);
    fixture.clock.step = 10;
    fixture.Settle();
    // The panel shows the page where the reader left the book, and not the list.
    EXPECT_FALSE(fixture.viewer->MenuOpen()) << ticks;
    EXPECT_GT(fixture.viewer->Shown(), shown) << ticks << "\n" << fixture.AllLines();
    EXPECT_EQ(fixture.Where(), "chapter 1 at 9+0") << ticks;
  }
}

TEST(BookViewer, KeepsThePageShownWhenThePressAfterGoesTheOtherWay) {
  Fixture fixture;
  fixture.Book("book", {Short(30)});
  fixture.Start();
  fixture.Settle();
  // Press Down, and press Up while the viewer draws that page. The viewer shows
  // nothing new.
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
  // The same is true if Up comes while the viewer writes the page to the panel.
  fixture.Press(Button::kDown);
  fixture.TickUntilWritten();
  fixture.Press(Button::kUp);
  fixture.Settle();
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
  EXPECT_EQ(fixture.viewer->Shown(), 1U);
  EXPECT_EQ(fixture.display.Count(Op::kRefresh), 1U);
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
  // Each chapter has one page.
  fixture.Book("book", {Short(9), Short(9), Short(9)});
  fixture.Start();
  fixture.Settle();
  // Press Down to reach the first page of chapter 2, and press Right while the
  // viewer looks for that page. The viewer goes to chapter 3.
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
  // Press Down, and press it three more times while the panel refreshes for
  // that page.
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

TEST(BookViewer, RapidReversalKeepsTheForwardPageInTheOldPlaneUntilTheReturnRefresh) {
  Fixture fixture(bn::hw::kTurnWaitUs);
  auto chapter = Short(60);
  chapter.blocks.at(9) = bn::test::BookParagraph("yy");  // The second page has gray letters.
  fixture.Book("book", {chapter});
  fixture.Start();
  fixture.Settle();
  const auto original = fixture.display.shownLevels;
  const auto switches = fixture.display.Count(Op::kPowerOff);
  fixture.Press(Button::kDown);
  fixture.TickUntilRefreshing();
  ASSERT_TRUE(fixture.display.powered);
  fixture.Press(Button::kDown);
  fixture.Press(Button::kUp);
  fixture.Press(Button::kUp);
  fixture.TickWhileBusy();
  fixture.Settle();
  EXPECT_EQ(fixture.PagesSaid(),
            (std::vector<std::string>{"chapter 1 at 0+0", "chapter 1 at 9+0", "chapter 1 at 0+0"}));
  EXPECT_EQ(fixture.display.Count(Op::kPowerOff), switches);
  EXPECT_EQ(fixture.planes.LastShow().mode, RefreshMode::kFast);
  EXPECT_FALSE(fixture.display.powered);
  EXPECT_EQ(fixture.display.shownLevels, original);
}

TEST(BookViewer, QueuedTurnsStillUseAFastRefreshAfter150MsOfLayout) {
  Fixture fixture(bn::hw::kTurnWaitUs);
  auto chapter = Short(90);
  chapter.blocks.at(9) = bn::test::BookParagraph("yy");
  fixture.Book("book", {chapter});
  fixture.Start();
  fixture.Settle();
  fixture.Press(Button::kDown);
  fixture.TickUntilRefreshing();
  for (int i = 0; i < 5; ++i) {
    fixture.Press(Button::kDown);
  }
  fixture.TickWhileBusy();
  fixture.TickUntilShown();
  ASSERT_TRUE(fixture.planes.WaitingForTurn());
  fixture.clock.now += 150'000;
  fixture.Settle();
  EXPECT_EQ(fixture.Where(), "chapter 1 at 54+0");
  EXPECT_EQ(fixture.planes.LastShow().mode, RefreshMode::kFast);
}

TEST(BookViewer, CanceledTurnSwitchesOffEvenWhenTheViewerHasNoNewPageToShow) {
  Fixture fixture(bn::hw::kTurnWaitUs);
  auto chapter = Short(60);
  chapter.blocks.at(9) = bn::test::BookParagraph("yy");
  fixture.Book("book", {chapter});
  fixture.Start();
  fixture.Settle();
  fixture.Press(Button::kDown);
  fixture.TickUntilRefreshing();
  fixture.Press(Button::kDown);
  fixture.Press(Button::kUp);
  fixture.TickWhileBusy();
  const auto pressed = fixture.clock.now;
  fixture.Settle();
  EXPECT_LT(fixture.clock.now - pressed, bn::hw::kTurnWaitUs);
  EXPECT_FALSE(fixture.planes.WaitingForTurn());
  EXPECT_FALSE(fixture.display.powered);
  EXPECT_EQ(fixture.display.Count(Op::kRefresh), 2U);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 9+0");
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
  // Press Down, and then Down, Down, and Up while the panel refreshes for that
  // page. The viewer shows the page after it.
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
  // Press Down, and then Up, Up, and Down during the refresh. The viewer goes
  // back to the page shown before that Down, and shows it as it was.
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
  // Press Down, and press it 18 more times while the panel refreshes for that
  // page. The viewer handles the first of them at once, keeps 16 waiting, and
  // drops the last.
  fixture.Press(Button::kDown);
  fixture.TickUntilRefreshing();
  for (int press = 0; press < 18; ++press) {
    fixture.Press(Button::kDown);
  }
  fixture.TickWhileBusy();
  fixture.Settle();
  EXPECT_EQ(fixture.LinesThatBegin("book: the viewer drops a press"),
            (std::vector<std::string>{"book: the viewer drops a press: 16 presses already wait"}));
  // The viewer skipped 15 pages and showed the 16th before it handled the last
  // press.
  EXPECT_EQ(fixture.Where(), "chapter 1 at 162+0");
  EXPECT_EQ(fixture.PagesSaid(), (std::vector<std::string>{"chapter 1 at 0+0", "chapter 1 at 9+0", "chapter 1 at 153+0",
                                                           "chapter 1 at 162+0"}));
}

TEST(BookViewer, WaitsForAFullRouteBeforeGoingPastTheEndOfABook) {
  Fixture fixture;
  fixture.Book("book", {Short(150)});
  fixture.Start();
  fixture.Settle();
  // The sixteenth Down reaches the last page. The next Down must wait until the
  // panel shows that page.
  for (std::size_t press = 0; press <= BookViewer::kMostLegs; ++press) {
    fixture.Press(Button::kDown);
  }
  fixture.Settle();
  EXPECT_EQ(fixture.PagesSaid(), (std::vector<std::string>{"chapter 1 at 0+0", "chapter 1 at 144+0"}));
  EXPECT_TRUE(fixture.viewer->MenuOpen());
  fixture.Go(Button::kUp);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 144+0");
  // The last page has six lines, and the previous page has nine.
  EXPECT_EQ(fixture.display.LevelAt(24, static_cast<std::size_t>(TopOfLine(5))), 0);
  EXPECT_EQ(fixture.display.LevelAt(24, static_cast<std::size_t>(TopOfLine(6))), 3);
  fixture.Wait(BookViewer::kSaveAfterUs);
  EXPECT_EQ(fixture.LeftAt("book"), "chapter 1 at 144+0");
  EXPECT_TRUE(fixture.Said("book: nothing after chapter 1 to show"));
}

TEST(BookViewer, ReversesAFullRouteWithoutShowingThePendingPage) {
  Fixture fixture;
  fixture.Book("book", {Short(200)});
  fixture.Start();
  fixture.Settle();
  for (std::size_t press = 0; press < BookViewer::kMostLegs; ++press) {
    fixture.Press(Button::kDown);
  }
  fixture.Press(Button::kUp);
  fixture.Settle();
  EXPECT_EQ(fixture.PagesSaid(), (std::vector<std::string>{"chapter 1 at 0+0", "chapter 1 at 135+0"}));
  EXPECT_EQ(fixture.Where(), "chapter 1 at 135+0");
  fixture.Wait(BookViewer::kSaveAfterUs);
  EXPECT_EQ(fixture.LeftAt("book"), "chapter 1 at 135+0");
}

TEST(BookViewer, HandlesEveryPressInTheMenuInOrderAndShowsTheMenuOnceAfterThem) {
  Fixture fixture;
  fixture.Book("book", {Short(12)});
  fixture.Start();
  fixture.Settle();
  // Press Confirm, and press Down twice before the panel shows the menu.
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
  // Back and then Down close the menu and show the next page.
  fixture.Press(Button::kBack);
  fixture.Press(Button::kDown);
  fixture.Settle();
  EXPECT_FALSE(fixture.viewer->MenuOpen());
  EXPECT_EQ(fixture.Where(), "chapter 1 at 9+0");
}

TEST(BookViewer, TurnsAPageWhereATouchLandsAndOpensTheMenuWithASwipe) {
  Fixture fixture;
  fixture.buttonRow = false;
  fixture.Book("book", {Short(12)});
  fixture.Start();
  fixture.Settle();
  fixture.Touch(900, 100);  // The right of the page: the next page.
  // The finger moves to the left third and then to the middle, and lifts there.
  // Only the place where it landed counts.
  fixture.Touch(100, 500, InputEventKind::kTouchMove);
  fixture.Touch(500, 500, InputEventKind::kTouchMove);
  fixture.Touch(500, 500, InputEventKind::kTouchLift);
  fixture.Settle();
  EXPECT_EQ(fixture.Where(), "chapter 1 at 9+0");
  EXPECT_FALSE(fixture.viewer->MenuOpen());
  fixture.Touch(100, 500);  // The left third: the previous page.
  fixture.Settle();
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
  fixture.Touch(500, 500);  // The middle of the page: the next page.
  fixture.Settle();
  EXPECT_EQ(fixture.Where(), "chapter 1 at 9+0");
  // In the top left corner, the touch is on the top edge, so the viewer acts
  // only when the finger lifts.
  fixture.Touch(0, 0);
  fixture.Touch(0, 0, InputEventKind::kTouchLift);
  fixture.Settle();
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
  fixture.SwipeDown();
  fixture.Settle();
  ASSERT_TRUE(fixture.viewer->MenuOpen());
  EXPECT_TRUE(fixture.viewer->ShownMenuSpots().parts.Has(bn::ui::PartSpots::Part::kBack));
}

TEST(BookViewer, BezelTapOpensTheTouchMenuAndCannotSelectAnItem) {
  Fixture fixture;
  fixture.buttonRow = false;
  fixture.Book("book", {Short(12)});
  fixture.Start();
  fixture.Settle();
  fixture.Touch(0, 0, InputEventKind::kBezelTap);
  fixture.Touch(0, 0, InputEventKind::kBezelTap);
  fixture.Settle();
  ASSERT_TRUE(fixture.viewer->MenuOpen());
  EXPECT_TRUE(fixture.viewer->ShownMenuSpots().parts.Has(bn::ui::PartSpots::Part::kBack));
  fixture.Touch(0, 0, InputEventKind::kBezelTap);
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->ShownMenuTitle(), "Menu");
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
}

TEST(BookViewer, CancellingAnEdgeTouchDiscardsThePendingPageTurn) {
  Fixture fixture;
  fixture.Book("book", {Short(12)});
  fixture.Start();
  fixture.Settle();
  fixture.Touch(900, 20);
  fixture.Touch(900, 20, InputEventKind::kTouchCancel);
  fixture.Touch(900, 20);
  fixture.Touch(900, 20, InputEventKind::kTouchCancel);
  fixture.Settle();
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
  EXPECT_FALSE(fixture.viewer->MenuOpen());
}

TEST(BookViewer, OpensTheMenuOnceAFingerSwipesDownFromTheTopOfThePage) {
  Fixture fixture;
  fixture.buttonRow = false;
  fixture.Book("book", {Short(12)});
  fixture.Start();
  fixture.Settle();
  // The finger lands at the right of the top edge, where a touch shows the next
  // page. It moves down by less than a swipe's length, and the viewer does
  // nothing yet.
  const std::uint16_t top = bn::ui::kSwipeEdge / 2;
  fixture.Touch(900, top);
  fixture.Touch(910, top + (bn::ui::kSwipeLength / 2), InputEventKind::kTouchMove);
  fixture.Settle();
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
  EXPECT_FALSE(fixture.viewer->MenuOpen());
  // When the finger has moved a swipe's length, the viewer opens the menu,
  // drawn for touch, before the finger lifts. Further moves and the lift do
  // nothing.
  fixture.Touch(920, top + bn::ui::kSwipeLength, InputEventKind::kTouchMove);
  fixture.Settle();
  ASSERT_TRUE(fixture.viewer->MenuOpen());
  EXPECT_EQ(fixture.viewer->ShownMenuTitle(), "Menu");
  EXPECT_TRUE(fixture.viewer->ShownMenuSpots().parts.Has(bn::ui::PartSpots::Part::kBack));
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
  // A tap at the right of the top edge shows the next page when the finger
  // lifts.
  fixture.Touch(900, 20);
  fixture.Settle();
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
  fixture.Touch(900, 20, InputEventKind::kTouchLift);
  fixture.Settle();
  EXPECT_EQ(fixture.Where(), "chapter 1 at 9+0");
  // A finger that lands at the left and moves further across than down shows
  // the previous page.
  fixture.Touch(100, 20);
  fixture.Touch(400, 20 + bn::ui::kSwipeLength, InputEventKind::kTouchMove);
  fixture.Touch(400, 20 + bn::ui::kSwipeLength, InputEventKind::kTouchLift);
  fixture.Settle();
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
  EXPECT_FALSE(fixture.viewer->MenuOpen());
  // If the panel never reports that a finger lifted, the viewer handles that
  // touch when the next finger lands. It shows the next page, and the swipe
  // then opens the menu.
  fixture.Touch(900, 20);
  fixture.SwipeDown();
  fixture.Settle();
  EXPECT_EQ(fixture.Where(), "chapter 1 at 9+0");
  EXPECT_TRUE(fixture.viewer->MenuOpen());
}

TEST(BookViewer, ASecondLandingDuringASwipeCannotChooseAnUnseenRow) {
  Fixture fixture;
  fixture.Book("book", {Short(12)});
  fixture.Start();
  fixture.Settle();
  // The touch panel can report one swipe as two, so that a finger lands again
  // before the viewer has drawn the menu.
  fixture.SwipeDown();
  fixture.Touch(500, 400);
  fixture.Settle();
  fixture.Touch(500, 400, InputEventKind::kTouchLift);
  fixture.Settle();
  ASSERT_EQ(fixture.viewer->ShownMenuTitle(), "Menu") << fixture.AllLines();

  // A tap works as soon as the panel shows the menu.
  fixture.TouchItem(1);
  fixture.Settle();
  ASSERT_EQ(fixture.viewer->ShownMenuTitle(), "Sleep screen") << fixture.AllLines();

  // Swipe back. A short second contact lands on the menu before the panel shows
  // it, and lifts after the refresh.
  fixture.Touch(20, 400);
  fixture.Touch(500, 400, InputEventKind::kTouchLift);
  fixture.TickUntilRefreshing();
  fixture.Touch(500, 400);
  fixture.Settle();
  fixture.Touch(500, 400, InputEventKind::kTouchLift);
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->ShownMenuTitle(), "Menu") << fixture.AllLines();
}

TEST(BookViewer, ASecondLandingDuringASwipeBackCannotTurnTheReturningPage) {
  Fixture fixture;
  fixture.buttonRow = false;
  fixture.Book("book", {Short(12)});
  fixture.Start();
  fixture.Settle();
  fixture.SwipeDown();
  fixture.Settle();
  fixture.Touch(20, 400);
  fixture.Touch(500, 400, InputEventKind::kTouchLift);
  fixture.Touch(500, 400);
  fixture.Touch(500, 400, InputEventKind::kTouchLift);
  fixture.Settle();
  ASSERT_FALSE(fixture.viewer->MenuOpen());
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0") << fixture.AllLines();
  fixture.Touch(500, 400);
  fixture.Touch(500, 400, InputEventKind::kTouchLift);
  fixture.Settle();
  EXPECT_EQ(fixture.Where(), "chapter 1 at 9+0");
}

TEST(BookViewer, KeepsButtonPressesWhenATapArrivesDuringTheOpeningSwipeRefresh) {
  Fixture fixture;
  fixture.Book("book", {Short(12)});
  fixture.Start();
  fixture.Settle();
  // These events come from a trace of an A4. One scan without a contact splits
  // the swipe in two. The second part, a move of 62 thousandths, looks like a
  // tap.
  using enum InputEventKind;
  fixture.Touch(573, 35);
  fixture.Touch(543, 162, kTouchMove);
  fixture.TickUntilRefreshing();
  fixture.Touch(543, 376, kTouchMove);
  fixture.Touch(543, 376, kTouchLift);
  fixture.clock.now += 18'965;
  fixture.Touch(550, 473);
  fixture.Touch(550, 535, kTouchMove);
  fixture.Touch(550, 535, kTouchLift);
  fixture.Press(Button::kDown);
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->ShownMenuTitle(), "Menu") << fixture.AllLines();
  EXPECT_TRUE(fixture.Said("book: menu: Menu, 4 items, the mark on 2")) << fixture.AllLines();
}

TEST(BookViewer, DoesNothingWithASwipeThatReachesTheMenuThatASwipeBeforeItOpened) {
  Fixture fixture;
  fixture.Book("book", {Short(12)});
  fixture.Start();
  fixture.Settle();
  // Swipe down twice before the panel shows the menu. The second swipe begins
  // at the top right, where the menu's title bar has Back.
  const auto swipe = [&fixture](std::uint16_t across) {
    const std::uint16_t top = 20;
    fixture.Touch(across, top);
    fixture.Touch(across, top + bn::ui::kSwipeLength, InputEventKind::kTouchMove);
    fixture.Touch(across, top + bn::ui::kSwipeLength, InputEventKind::kTouchLift);
  };
  swipe(500);
  swipe(990);
  fixture.Settle();
  // The first swipe opens the menu, and the second does not close it.
  ASSERT_TRUE(fixture.viewer->MenuOpen()) << fixture.AllLines();
  EXPECT_EQ(fixture.viewer->ShownMenuTitle(), "Menu");
  EXPECT_TRUE(fixture.Said("book: a swipe down from 500/20 on the page: menu")) << fixture.AllLines();
  EXPECT_TRUE(fixture.Said("book: a swipe down from 990/20 in the menu: nothing")) << fixture.AllLines();
  EXPECT_FALSE(fixture.Said("book: the menu is closed")) << fixture.AllLines();
}

TEST(BookViewer, DrawsTheMenuForAFingerBeforeTheFirstTouchOnADeviceWithoutARowOfButtons) {
  for (const bool buttons : {false, true}) {
    SCOPED_TRACE(buttons);
    Fixture fixture;
    fixture.buttonRow = buttons;
    fixture.Book("book", {Short(12)});
    fixture.Start();
    fixture.Settle();
    fixture.Go(Button::kConfirm);
    ASSERT_TRUE(fixture.viewer->MenuOpen());
    EXPECT_EQ(fixture.viewer->ShownMenuSpots().parts.Has(bn::ui::PartSpots::Part::kBack), !buttons);
  }
}

TEST(BookViewer, SinglePageMenuIgnoresDragsAcrossRowsAndTakesATapOnLift) {
  Fixture fixture;
  fixture.buttonRow = false;
  fixture.Book("book", {Short(12)});
  fixture.Start();
  fixture.Settle();
  fixture.SwipeDown();
  fixture.Settle();
  ASSERT_TRUE(fixture.viewer->MenuOpen());
  ASSERT_FALSE(fixture.viewer->ShownMenuSpots().Gestures().paged);

  // Move past the threshold, and then return to where the finger landed before
  // it lifts.
  fixture.Touch(950, 530);
  fixture.Touch(700, 530, InputEventKind::kTouchMove);
  fixture.Touch(950, 530, InputEventKind::kTouchLift);
  fixture.Settle();
  ASSERT_EQ(fixture.viewer->ShownMenuTitle(), "Menu") << fixture.AllLines();
  // A short flick can pass the threshold only when the finger lifts.
  fixture.Touch(500, 400);
  fixture.Touch(500, 250, InputEventKind::kTouchLift);
  fixture.Settle();
  ASSERT_EQ(fixture.viewer->ShownMenuTitle(), "Menu") << fixture.AllLines();

  fixture.Touch(500, 400);
  fixture.Settle();
  ASSERT_EQ(fixture.viewer->ShownMenuTitle(), "Menu");
  fixture.Touch(500, 410, InputEventKind::kTouchLift);
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->ShownMenuTitle(), "Sleep screen") << fixture.AllLines();
}

TEST(BookViewer, SwipingRightGoesBackOneLevelAndThenReturnsToTheBook) {
  Fixture fixture;
  fixture.buttonRow = false;
  fixture.Book("book", {Short(12)});
  fixture.Start();
  fixture.Settle();
  fixture.SwipeDown();
  fixture.Settle();
  fixture.TouchItem(1);
  fixture.Settle();
  ASSERT_EQ(fixture.viewer->ShownMenuTitle(), "Sleep screen");
  const auto choice = fixture.viewer->SleepScreenChosen();
  fixture.Touch(20, 300);
  fixture.Settle();
  ASSERT_EQ(fixture.viewer->ShownMenuTitle(), "Sleep screen");
  fixture.Touch(350, 320, InputEventKind::kTouchMove);
  fixture.Settle();
  ASSERT_EQ(fixture.viewer->ShownMenuTitle(), "Menu");
  fixture.Touch(800, 320, InputEventKind::kTouchMove);
  fixture.Touch(900, 320, InputEventKind::kTouchLift);
  fixture.Settle();
  ASSERT_TRUE(fixture.viewer->MenuOpen());
  EXPECT_EQ(fixture.viewer->SleepScreenChosen(), choice);
  EXPECT_TRUE(fixture.Said("book: a swipe right from 20/300 in the menu: back"));
  fixture.Touch(30, 450);
  fixture.Touch(500, 450, InputEventKind::kTouchLift);
  fixture.Settle();
  EXPECT_FALSE(fixture.viewer->MenuOpen());
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
}

TEST(BookViewer, ChoosesWhatATouchLandsOnInTheMenuThePanelShows) {
  Fixture fixture;
  fixture.buttonRow = false;
  fixture.Book("book", {Short(12)});
  fixture.Start();
  fixture.Settle();
  fixture.SwipeDown();
  fixture.Settle();
  ASSERT_TRUE(fixture.viewer->MenuOpen());
  // A touch on the second item opens the list of sleep screens. Its rows have no
  // second line, so a touch at the same place is then on its second row. That
  // touch chooses the sleep screen, and the viewer returns to the menu.
  const auto& second = fixture.viewer->ShownMenuSpots().parts.rows.at(1);
  const auto y = (second.top + second.bottom) / 2;
  fixture.TouchAt(200, y);
  fixture.Settle();
  ASSERT_EQ(fixture.viewer->ShownMenuTitle(), "Sleep screen") << fixture.AllLines();
  fixture.TouchAt(200, y);
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->SleepScreenChosen(), bn::reader::SleepScreen::kBand) << fixture.AllLines();
  EXPECT_EQ(fixture.viewer->ShownMenuTitle(), "Menu");
  // Touch Back in the title bar twice. The first touch leaves the list, and the
  // second closes the menu and shows the page again.
  fixture.TouchItem(1);
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->ShownMenuTitle(), "Sleep screen");
  fixture.TouchBack();
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->ShownMenuTitle(), "Menu");
  fixture.TouchBack();
  fixture.Settle();
  EXPECT_FALSE(fixture.viewer->MenuOpen());
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
}

// ---- The Text page ----

// Sends a finger's event of `kind` in row `row` of the Text page shown. The
// finger is at the value `value` of `most` along the row's track, or in the
// middle of the page if the row has no track.
void FingerOnRow(Fixture& fixture, std::size_t row, int value, int most, InputEventKind kind) {
  const bn::ui::PartSpots::Row& at = fixture.viewer->ShownPageSpots().rows.at(row);
  const std::int32_t x =
      at.from == at.to ? fixture.viewer->PageWidth() / 2 : at.from + (((at.to - at.from) * value) / most);
  const std::int32_t y = (at.top + at.bottom) / 2;
  fixture.Touch(static_cast<std::uint16_t>(((x * 1000) + 239) / 240),
                static_cast<std::uint16_t>(((y * 1000) + 399) / 400), kind);
}

TEST(BookViewer, LaysTextOutOnceForTheChoicesMadeOnTheTextPageBetweenTwoDrawingsOfIt) {
  Fixture fixture;
  fixture.Book("book", {Short(12)});
  fixture.Start();
  fixture.Settle();
  ASSERT_TRUE(fixture.Choose({"Text"}, true));
  EXPECT_EQ(fixture.viewer->ShownMenuTitle(), "Text");
  EXPECT_TRUE(fixture.Said("book: menu: Text: Serif, Large, Left, margin 24 px, the mark on 1")) << fixture.AllLines();
  const std::size_t shown = fixture.LinesThatBegin("book: menu: Text: ").size();
  // The viewer handles presses at once while the panel refreshes: one for the
  // typeface, and then two that mark Size and lower it.
  fixture.Press(Button::kRight);
  fixture.TickUntilRefreshing();
  fixture.Press(Button::kDown);
  fixture.Press(Button::kLeft);
  EXPECT_EQ(fixture.viewer->ShownMenuText(1).value, "Small");
  // The text still has the size that the panel shows.
  EXPECT_EQ(fixture.viewer->Size(), 30);
  EXPECT_EQ(fixture.viewer->Role(), bn::draw::FaceRole::kSans);
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->Size(), 20);
  EXPECT_EQ(fixture.LinesThatBegin("book: menu: Text: ").size(), shown + 2) << fixture.AllLines();
  EXPECT_TRUE(fixture.Said("book: menu: Text: Sans, Small, Left, margin 24 px, the mark on 2")) << fixture.AllLines();
  EXPECT_EQ(fixture.LinesThatBegin("book: laid out in the ").size(), 2U) << fixture.AllLines();
  // The viewer does not lay out a page of the book until the menu closes.
  EXPECT_EQ(fixture.viewer->Shown(), 1U);
  fixture.Go(Button::kBack);
  fixture.Go(Button::kBack);
  EXPECT_EQ(fixture.viewer->Shown(), 2U);
  EXPECT_FALSE(fixture.viewer->MenuOpen());
}

TEST(BookViewer, KeepsAChoiceMadeOnTheTextPageWhenTheReaderLeavesTheMenuBeforeThePanelShowsIt) {
  Fixture fixture;
  fixture.Book("book", {Short(12)});
  fixture.Start();
  fixture.Settle();
  ASSERT_TRUE(fixture.Choose({"Text"}, true));
  fixture.Press(Button::kRight);
  fixture.TickUntilRefreshing();
  // While the panel still refreshes, mark Size and lower it, press Back to
  // return to the list, and press Back again to close the menu.
  fixture.Press(Button::kDown);
  fixture.Press(Button::kLeft);
  fixture.Press(Button::kBack);
  fixture.Press(Button::kBack);
  fixture.Settle();
  EXPECT_FALSE(fixture.viewer->MenuOpen());
  EXPECT_EQ(fixture.viewer->Size(), 20);
  EXPECT_EQ(fixture.viewer->Role(), bn::draw::FaceRole::kSans);
  EXPECT_EQ(fixture.viewer->Glyphs()[0].height, HeightIn(kSans, 20));
}

TEST(BookViewer, KeepsAChoiceMadeOnTheTextPageAsTheDeviceGoesToSleep) {
  Fixture fixture;
  fixture.Book("book", {Short(12)});
  fixture.Start();
  fixture.Settle();
  ASSERT_TRUE(fixture.Choose({"Text"}, true));
  fixture.Press(Button::kRight);
  fixture.TickUntilRefreshing();
  fixture.Press(Button::kDown);
  fixture.Press(Button::kLeft);
  fixture.viewer->Sleep();
  fixture.Settle();
  ASSERT_EQ(fixture.viewer->CurrentState(), BookViewer::State::kAsleep);
  fixture.StartAgain();
  EXPECT_EQ(fixture.viewer->Size(), 20);
  EXPECT_EQ(fixture.viewer->Role(), bn::draw::FaceRole::kSans);
}

TEST(BookViewer, LaysTheTextPagesSampleOutAsItsPagesAre) {
  Fixture fixture;
  fixture.Book("book", {Short(12)});
  fixture.Start();
  fixture.Settle();
  // Returns where the sample's lines end, below the page's rows: the right edge
  // of each line's last glyph.
  const auto ends = [&fixture] {
    const std::int32_t from = fixture.viewer->ShownPageSpots().rows[2].bottom;
    std::map<int, int> lines;
    for (const BookViewer::Placed& glyph : fixture.viewer->Glyphs()) {
      if (glyph.kind == BookViewer::Placed::Kind::kGlyph && glyph.y >= from) {
        // Letters of different heights have the same baseline.
        int& end = lines[glyph.y + glyph.height];
        end = std::max(end, glyph.x + glyph.width);
      }
    }
    std::vector<int> found;
    found.reserve(lines.size());
    for (const auto& [baseline, end] : lines) {
      found.push_back(end);
    }
    found.pop_back();  // The lowest line holds the buttons' labels.
    return found;
  };
  ASSERT_TRUE(fixture.ChooseText("Size", "Small", true));
  const std::vector<int> ragged = ends();
  ASSERT_GE(ragged.size(), 3U) << fixture.AllLines();
  EXPECT_NE(*std::ranges::min_element(ragged), *std::ranges::max_element(ragged));
  while (fixture.viewer->MenuOpen()) {
    fixture.Go(Button::kBack);
  }
  // Justified lines all end at nearly the same edge. The test's panel has no
  // room for the sample's last line.
  ASSERT_TRUE(fixture.ChooseText("Alignment", "Justified", true));
  const std::vector<int> justified = ends();
  ASSERT_GE(justified.size(), 3U) << fixture.AllLines();
  EXPECT_LE(*std::ranges::max_element(justified) - *std::ranges::min_element(justified), 2);
}

TEST(BookViewer, TurnsItsPagesAsBeforeOnceTheTextPageHasLaidOutItsSample) {
  // Returns the pages that Down and Up show, with or without a visit to the
  // Text page first. The viewer draws the next page ahead before the menu
  // opens.
  const auto pages = [](bool text) {
    Fixture fixture;
    fixture.drawAhead = true;
    fixture.Book("book", {bn::test::viewer::LongChapter()});
    fixture.Start();
    fixture.Settle();
    fixture.Go(Button::kDown);
    if (text) {
      EXPECT_TRUE(fixture.Choose({"Text"}));
    }
    std::vector<std::string> where = {fixture.Where()};
    for (const Button button : {Button::kDown, Button::kDown, Button::kUp, Button::kUp, Button::kUp}) {
      fixture.Go(button);
      where.push_back(fixture.Where() + ", " + std::to_string(fixture.viewer->Lines().size()));
    }
    return where;
  };
  EXPECT_EQ(pages(true), pages(false));
}

TEST(BookViewer, SetsTheSizeWhereAFingerLeavesItsSliderAndATypefaceAtEachTouch) {
  Fixture fixture;
  fixture.Book("book", {Short(12)});
  fixture.Start();
  fixture.Settle();
  fixture.SwipeDown();
  fixture.Settle();
  fixture.TouchItem(0);
  fixture.Settle();
  ASSERT_TRUE(fixture.viewer->TextOpen()) << fixture.AllLines();
  const std::size_t shown = fixture.LinesThatBegin("book: menu: Text: ").size();
  // The finger moves Size from Large to Small. The viewer draws nothing and
  // lays out nothing until the finger lifts.
  FingerOnRow(fixture, 1, 1, 1, InputEventKind::kTouch);
  fixture.Settle();
  FingerOnRow(fixture, 1, 0, 1, InputEventKind::kTouchMove);
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->ShownMenuText(1).value, "Small");
  EXPECT_EQ(fixture.viewer->Size(), 30);
  EXPECT_EQ(fixture.LinesThatBegin("book: menu: Text: ").size(), shown);
  FingerOnRow(fixture, 1, 0, 1, InputEventKind::kTouchLift);
  const bn::ui::PartSpots::Row row = fixture.viewer->ShownPageSpots().rows[2];
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->Size(), 20) << fixture.AllLines();
  EXPECT_EQ(fixture.LinesThatBegin("book: menu: Text: ").size(), shown + 1);
  // The rows do not move when the size changes.
  EXPECT_EQ(fixture.viewer->ShownPageSpots().rows[2].top, row.top);
  // Two quick touches in the middle of Typeface each act when the finger lands.
  FingerOnRow(fixture, 0, 0, 1, InputEventKind::kTouch);
  EXPECT_EQ(fixture.viewer->ShownMenuText(0).value, "Sans");
  FingerOnRow(fixture, 0, 0, 1, InputEventKind::kTouchLift);
  FingerOnRow(fixture, 0, 0, 1, InputEventKind::kTouch);
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->ShownMenuText(0).value, "Serif");
  EXPECT_EQ(fixture.viewer->Role(), bn::draw::FaceRole::kSerif);
}

TEST(BookViewer, AnEdgeTapChoosesTypefaceOnLiftAndASwipeLeavesItAlone) {
  Fixture fixture;
  fixture.buttonRow = false;
  fixture.Book("book", {Short(12)});
  fixture.Start();
  fixture.Settle();
  fixture.SwipeDown();
  fixture.Settle();
  fixture.TouchItem(0);
  fixture.Settle();
  ASSERT_TRUE(fixture.viewer->TextOpen());
  const auto row = fixture.viewer->ShownPageSpots().rows[0];
  const auto y = static_cast<std::uint16_t>((row.top + row.bottom) * 500 / fixture.viewer->PageHeight());
  fixture.Touch(10, y);
  EXPECT_EQ(fixture.viewer->ShownMenuText(0).value, "Serif");
  fixture.Touch(20, y, InputEventKind::kTouchLift);
  fixture.Settle();
  ASSERT_EQ(fixture.viewer->ShownMenuText(0).value, "Sans");
  fixture.Touch(10, y);
  fixture.Touch(500, y, InputEventKind::kTouchLift);
  fixture.Settle();
  ASSERT_EQ(fixture.viewer->ShownMenuTitle(), "Menu");
  EXPECT_EQ(fixture.viewer->Role(), bn::draw::FaceRole::kSans);
}

TEST(BookViewer, HasNoWorkWaitingWhileAPressInTheMenuWaitsForThePanelToShowTheMenu) {
  Fixture fixture;
  fixture.Book("book", {Short(12)});
  fixture.Start();
  fixture.Settle();
  // Press Confirm, and press Down while the panel refreshes to show the menu.
  // The press waits for the panel. The turns until then have nothing to do, so
  // the loop pauses between them.
  fixture.Press(Button::kConfirm);
  fixture.TickUntilRefreshing();
  ASSERT_TRUE(fixture.viewer->MenuOpen());
  fixture.Press(Button::kDown);
  fixture.TickWhileBusy();
  EXPECT_FALSE(fixture.viewer->WorkWaiting());
  // When the panel has finished with the menu, the viewer has work again. In
  // the next turn, it handles the press and moves the mark.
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
  // Each chapter has one page, and the third is not imported.
  fixture.EpubBook("book", "/books/book.epub", 3, 5, {0, 1});
  fixture.Start();
  fixture.Settle();
  ASSERT_EQ(fixture.Where(), "chapter 1 at 0+0");
  // Press Down, and press it again while the viewer looks for that page, so
  // that the viewer imports the third chapter.
  fixture.clock.step = 100'000;
  fixture.Press(Button::kDown);
  fixture.viewer->Tick();
  fixture.Press(Button::kDown);
  for (int turn = 0; turn < 1000 && fixture.viewer->ImportTitle().empty(); ++turn) {
    fixture.viewer->Tick();
  }
  ASSERT_TRUE(fixture.viewer->Importing()) << fixture.AllLines();
  // Up cancels the import, and the viewer shows the page that it skipped.
  fixture.Press(Button::kUp);
  fixture.clock.step = SteppingClock{}.step;
  fixture.Settle();
  EXPECT_FALSE(fixture.viewer->Importing());
  EXPECT_TRUE(fixture.Said("book: a press the other way cancels the chapter's import"));
  EXPECT_EQ(fixture.viewer->ChaptersImported(), 0U);
  EXPECT_EQ(fixture.Where(), "chapter 2 at 0+0");
}

// Presses Down to request the next chapter, whose import takes seconds, so that
// the panel shows the note that the chapter is being prepared. Then runs the
// loop until the viewer has drawn the note that the import ends with (`drawn`)
// and has begun to write it to the panel.
template <typename Drawn>
void PressDownAndWaitUntilANoteIsWritten(Fixture& fixture, Drawn drawn) {
  fixture.clock.step = 300'000;
  fixture.Press(Button::kDown);
  std::size_t written = SIZE_MAX;
  for (int turn = 0; turn < 100'000 && fixture.display.Count(Op::kWrite) <= written; ++turn) {
    if (written == SIZE_MAX && drawn()) {
      written = fixture.display.Count(Op::kWrite);
    }
    fixture.display.busy = false;
    fixture.viewer->Tick();
  }
  ASSERT_GT(fixture.display.Count(Op::kWrite), written) << fixture.AllLines();
  ASSERT_FALSE(fixture.viewer->ImportTitle().empty()) << fixture.AllLines();
  fixture.clock.step = SteppingClock{}.step;
}

TEST(BookViewer, ShowsTheNoteOfARefusedChapterAgainWhenAPressTheOtherWayAbandonsTheNextChaptersNote) {
  // The importer refuses the second chapter because it is not XML, and the
  // third because the EPUB does not have its file.
  std::vector<bn::test::BookFile> files = bn::test::BookOfChapters(3, 5);
  for (bn::test::BookFile& file : files) {
    if (file.name == "OPS/text/c1.xhtml") {
      file.contents = "not XML";
    }
  }
  std::erase_if(files, [](const bn::test::BookFile& file) { return file.name == "OPS/text/c2.xhtml"; });
  Fixture fixture;
  fixture.image = bn::test::viewer::ImageWithDigits();
  fixture.storage.Put("/books/book.epub", bn::test::Epub(files));
  fixture.EpubBook("book", "/books/book.epub", 3, 5, {0, 1});
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kDown);
  ASSERT_EQ(fixture.viewer->Chapter(), 1U);
  ASSERT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kRefused);
  const std::vector<std::uint8_t> levels = fixture.display.shownLevels;
  const std::string_view text = fixture.viewer->NoteText();
  ASSERT_EQ(text, "This chapter is not formatted correctly in the book, so it cannot be shown.");

  PressDownAndWaitUntilANoteIsWritten(fixture, [&fixture] { return fixture.viewer->Chapter() == 2; });
  ASSERT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kRefused);
  ASSERT_NE(fixture.viewer->NoteText(), text);
  fixture.Press(Button::kUp);
  fixture.Settle();
  EXPECT_TRUE(fixture.Said("book: a press the other way abandons the pending page")) << fixture.AllLines();
  EXPECT_EQ(fixture.viewer->Chapter(), 1U);
  EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kRefused);
  EXPECT_EQ(fixture.viewer->NoteTitle(), "Chapter 2 of 3 cannot be shown");
  EXPECT_EQ(fixture.viewer->NoteText(), text);
  EXPECT_TRUE(fixture.display.shownLevels == levels);
  const std::vector<std::string> notes = fixture.LinesThatBegin("book: chapter 2: the note that it is ");
  ASSERT_EQ(notes.size(), 2U) << fixture.AllLines();
  EXPECT_TRUE(notes[1].starts_with("book: chapter 2: the note that it is refused (not XML)")) << notes[1];
}

TEST(BookViewer, ShowsWhyItCouldNotImportAChapterAgainWhenAPressTheOtherWayAbandonsTheNextChaptersNote) {
  Fixture fixture;
  fixture.image = bn::test::viewer::ImageWithDigits();
  fixture.EpubBook("book", "/books/book.epub", 3, 5, {0});
  const std::vector<std::uint8_t> epub = fixture.storage.Contents("/books/book.epub");
  const std::uint32_t modified = fixture.storage.entries.at("/books/book.epub").modified;
  fixture.Start();
  fixture.Settle();
  // The EPUB is not on the card when the viewer imports the second chapter.
  ASSERT_EQ(fixture.storage.Remove("/books/book.epub"), bn::core::StorageStatus::kOk);
  fixture.Go(Button::kDown);
  ASSERT_EQ(fixture.viewer->Chapter(), 1U);
  ASSERT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kNotImported);
  ASSERT_EQ(fixture.viewer->WhyNotImported(), BookViewer::NotImported::kNoEpub);
  const std::vector<std::uint8_t> levels = fixture.display.shownLevels;
  const std::string_view text = fixture.viewer->NoteText();

  // The EPUB is back for the third chapter, but the test has the bundle open.
  fixture.storage.Put("/books/book.epub", epub);
  fixture.storage.entries.at("/books/book.epub").modified = modified;
  const bn::core::FileHandle other =
      fixture.storage.Open(Fixture::BundleOf("book"), bn::core::OpenMode::kRead).value_or(bn::core::kNoFile);
  ASSERT_NE(other, bn::core::kNoFile);
  PressDownAndWaitUntilANoteIsWritten(fixture, [&fixture] { return fixture.viewer->Chapter() == 2; });
  ASSERT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kNotImported);
  ASSERT_EQ(fixture.viewer->WhyNotImported(), BookViewer::NotImported::kFailed);
  ASSERT_NE(fixture.viewer->NoteText(), text);
  fixture.Press(Button::kUp);
  fixture.Settle();
  EXPECT_TRUE(fixture.Said("book: a press the other way abandons the pending page")) << fixture.AllLines();
  EXPECT_EQ(fixture.viewer->Chapter(), 1U);
  EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kNotImported);
  EXPECT_EQ(fixture.viewer->NoteTitle(), "Chapter 2 of 3 cannot be opened");
  EXPECT_EQ(fixture.viewer->NoteText(), text);
  EXPECT_TRUE(fixture.display.shownLevels == levels);
  // The log gives the reason in the note shown, and not the reason of the last
  // failure.
  const std::vector<std::string> notes = fixture.LinesThatBegin("book: chapter 2: the note that it is ");
  ASSERT_EQ(notes.size(), 2U) << fixture.AllLines();
  EXPECT_TRUE(notes[1].starts_with("book: chapter 2: the note that it is not imported (its EPUB is not on the card)"))
      << notes[1];
}

TEST(BookViewer, ShowsAChaptersNoteAgainWithTheBooksChapterCountWhereItCouldNotReadTheBundleAgain) {
  // The last write of the third chapter's import to the bundle commits the
  // chapter.
  int commit = 0;
  const auto open = [](Fixture& fixture) {
    std::vector<bn::test::BookFile> files = bn::test::BookOfChapters(3, 5);
    for (bn::test::BookFile& file : files) {
      if (file.name == "OPS/text/c1.xhtml") {
        file.contents = "not XML";
      }
    }
    fixture.image = bn::test::viewer::ImageWithDigits();
    fixture.storage.Put("/books/book.epub", bn::test::Epub(files));
    fixture.EpubBook("book", "/books/book.epub", 3, 5, {0, 1});
    fixture.Start();
    fixture.Settle();
    fixture.Go(Button::kDown);
    fixture.Wait(BookViewer::kSaveAfterUs + 1000);
    ASSERT_EQ(fixture.viewer->Chapter(), 1U);
    ASSERT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kRefused);
  };
  {
    Fixture fixture;
    open(fixture);
    const std::size_t before = fixture.storage.written.size();
    fixture.Go(Button::kDown);
    ASSERT_EQ(fixture.Where(), "chapter 3 at 0+0");
    for (std::size_t write = before; write < fixture.storage.written.size(); ++write) {
      if (fixture.storage.written[write].path == Fixture::BundleOf("book")) {
        commit = static_cast<int>(write - before);
      }
    }
  }
  ASSERT_GT(commit, 0);

  // The card fails the commit, and then every read when the viewer opens the
  // bundle again.
  Fixture fixture;
  open(fixture);
  const std::vector<std::uint8_t> levels = fixture.display.shownLevels;
  fixture.storage.failWriteAfter = commit;
  PressDownAndWaitUntilANoteIsWritten(fixture, [&fixture] {
    fixture.storage.failReads = fixture.storage.writesFailed != 0;
    return !fixture.viewer->HasPage();
  });
  ASSERT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kBookNotOpened) << fixture.AllLines();
  fixture.Press(Button::kUp);
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kRefused) << fixture.AllLines();
  EXPECT_EQ(fixture.viewer->NoteTitle(), "Chapter 2 of 3 cannot be shown");
  EXPECT_TRUE(fixture.display.shownLevels == levels);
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
  const auto page =
      std::ranges::find_if(lines, [](const std::string& line) { return line.starts_with("book: chapter 1 at 0+0"); });
  const auto menu = std::ranges::find(lines, "book: menu: Menu, 4 items, the mark on 1");
  ASSERT_NE(page, lines.end()) << fixture.AllLines();
  ASSERT_NE(menu, lines.end()) << fixture.AllLines();
  EXPECT_LT(page, menu);
  // When the menu closes, the viewer shows the page again with a fast refresh.
  fixture.Go(Button::kBack);
  EXPECT_FALSE(fixture.viewer->MenuOpen());
  EXPECT_EQ(fixture.BookPlace(), 0U);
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

  // The menu has its title and one item on each line. The panel shows it with a
  // fast refresh.
  fixture.Go(Button::kConfirm);
  ASSERT_TRUE(fixture.viewer->MenuOpen());
  EXPECT_EQ(fixture.viewer->ShownMenuTitle(), "Menu");
  ASSERT_EQ(fixture.viewer->ShownMenuCount(), 4U);
  EXPECT_EQ(fixture.viewer->ShownMenuLabel(0), "Text");
  EXPECT_EQ(fixture.viewer->ShownMenuText(0).value, "Serif, large, left");
  EXPECT_EQ(fixture.viewer->ShownMenuLabel(1), "Sleep screen");
  EXPECT_EQ(fixture.viewer->ShownMenuText(1).value, "The book's cover");
  EXPECT_EQ(fixture.viewer->ShownMenuLabel(2), "Reading statistics");
  EXPECT_EQ(fixture.viewer->ShownMenuLabel(3), "Library");
  EXPECT_TRUE(fixture.Said("book: menu: Menu, 4 items, the mark on 1"));
  EXPECT_EQ(fixture.Refreshes().back(), RefreshMode::kFast);
  // The panel shows the title, the four items, and the buttons' labels in the
  // sans, in six lines of glyphs, and not the page's text.
  const std::span<const BookViewer::Placed> menu = fixture.viewer->Glyphs();
  ASSERT_FALSE(menu.empty());
  std::vector<int> tops;
  for (const BookViewer::Placed& glyph : menu) {
    if (glyph.height == HeightIn(kSans, 20)) {
      tops.push_back(glyph.y);
    }
  }
  std::ranges::sort(tops);
  tops.erase(std::ranges::unique(tops).begin(), tops.end());
  EXPECT_EQ(tops.size(), 6U);

  // Down moves the mark, and the viewer shows the menu again. A list in the
  // menu opens with the mark on the option in use, and Back leaves the list.
  fixture.Go(Button::kDown);
  EXPECT_EQ(fixture.viewer->TheMenu().Mark(), 1U);
  EXPECT_TRUE(fixture.Said("book: menu: Menu, 4 items, the mark on 2"));
  fixture.Go(Button::kConfirm);
  EXPECT_EQ(fixture.viewer->ShownMenuTitle(), "Sleep screen");
  EXPECT_EQ(fixture.viewer->TheMenu().Mark(), 0U);
  fixture.Go(Button::kBack);
  EXPECT_EQ(fixture.viewer->ShownMenuTitle(), "Menu");
  EXPECT_EQ(fixture.viewer->Shown(), 2U);

  // When the menu closes, the viewer shows the same page again, unchanged, with
  // a fast refresh.
  fixture.Go(Button::kBack);
  EXPECT_FALSE(fixture.viewer->MenuOpen());
  EXPECT_TRUE(fixture.Said("book: the menu is closed"));
  EXPECT_EQ(fixture.Where(), "chapter 1 at 9+0");
  EXPECT_EQ(fixture.viewer->Glyphs().size(), glyphs);
  EXPECT_EQ(fixture.viewer->Shown(), 3U);
  EXPECT_EQ(fixture.Refreshes().back(), RefreshMode::kFast);
  // The buttons then act on the page again.
  fixture.Go(Button::kDown);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 18+0");
}

TEST(BookViewer, NamesEachBookInTheLibraryByItsTitleOrElseByItsFileWithoutTheEnding) {
  Fixture fixture;
  fixture.Book("alice", {Short(1)});
  fixture.Book("plain", {Short(1)});
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kBack);
  ASSERT_NE(fixture.switcher->Library(), nullptr);
  ASSERT_EQ(fixture.switcher->Library()->List().Source().MenuCount(0), 2U);
  // The bundle of the open book has no title. The EPUB of the other book has
  // one.
  EXPECT_EQ(fixture.switcher->Library()->List().Source().MenuTextAt(0, 0).label, "alice");
  EXPECT_EQ(fixture.switcher->Library()->List().Source().MenuTextAt(0, 1).label, "Chapters");
  fixture.Go(Button::kDown);
  fixture.Go(Button::kConfirm);
  fixture.Settle();
  EXPECT_EQ(fixture.BookPlace(), 1U);
}

TEST(BookViewer, ShowsAListLongerThanThePageAPageOfItsItemsAtATime) {
  Fixture fixture;
  for (int book = 0; book < 40; ++book) {
    fixture.Book("book-" + std::to_string(100 + book), {Short(1)});
  }
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kBack);
  ASSERT_NE(fixture.switcher->Library(), nullptr);
  ASSERT_EQ(fixture.switcher->Library()->List().Source().MenuCount(0), 40U);
  EXPECT_EQ(fixture.switcher->Library()->List().Mark(), 0U);  // The open book.
  // The first page of the list has less room for rows than the other pages. The
  // open book has a heading, the other books have a second heading, and the
  // open book's row is higher than the others.
  const std::size_t first = fixture.switcher->Library()->Spots().parts.count;
  ASSERT_GT(first, 1U);
  EXPECT_EQ(fixture.switcher->Library()->Spots().first, 0U);
  // Press Right twice before the panel shows the next page of the list, and
  // then press Left to go back.
  fixture.Press(Button::kRight);
  fixture.Press(Button::kRight);
  fixture.Settle();
  const std::size_t rows = fixture.switcher->Library()->Spots().parts.count;
  ASSERT_GT(rows, first);
  ASSERT_LT(first + rows, 40U);
  EXPECT_EQ(fixture.switcher->Library()->List().Mark(), first + rows);
  EXPECT_EQ(fixture.switcher->Library()->Spots().first, first + rows);
  fixture.Go(Button::kLeft);
  EXPECT_EQ(fixture.switcher->Library()->List().Mark(), first);
  fixture.Go(Button::kLeft);
  // Up moves the mark past the tabs to the last book, and the library shows the
  // last page of the list.
  fixture.Go(Button::kUp);
  EXPECT_TRUE(fixture.Said("library: 40 books, the mark on the tabs"));
  fixture.Go(Button::kUp);
  EXPECT_EQ(fixture.switcher->Library()->List().Mark(), 39U);
  EXPECT_TRUE(fixture.Said("library: 40 books, the mark on 40"));
  EXPECT_EQ(fixture.switcher->Library()->Spots().first, 39U - ((39U - first) % rows));
  // The last book opens when the reader chooses it, and the menu closes.
  fixture.Go(Button::kConfirm);
  EXPECT_FALSE(fixture.viewer->MenuOpen());
  EXPECT_EQ(fixture.BookPlace(), 39U);
}

TEST(BookViewer, IgnoresAReleasedOrHeldButton) {
  Fixture fixture;
  fixture.Book("a", {Short(1)});
  fixture.Book("b", {Short(1)});
  fixture.Start();
  fixture.Settle();
  // The reader releases a button that they held before the viewer started.
  fixture.Send(Button::kConfirm, InputEventKind::kRelease);
  fixture.Send(Button::kDown, InputEventKind::kHold);
  fixture.Settle();
  EXPECT_FALSE(fixture.viewer->MenuOpen());
  EXPECT_EQ(fixture.BookPlace(), 0U);
  EXPECT_EQ(fixture.viewer->Shown(), 1U);
  EXPECT_EQ(fixture.display.Count(Op::kRefresh), 1U);
}

}  // namespace
