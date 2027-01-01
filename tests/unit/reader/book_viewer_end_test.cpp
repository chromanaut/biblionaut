#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "bundle_builder.h"
#include "display_fakes.h"
#include "epub/import_reason.h"
#include "reader/book_viewer.h"
#include "storage_fakes.h"
#include "ui/actions.h"
#include "viewer_fixture.h"

// The list that the viewer shows when a press requests a page after the last
// page of a book.

namespace {

using bn::core::Button;
using bn::core::InputEventKind;
using bn::reader::BookViewer;
using bn::test::FakeDisplay;
using bn::test::viewer::Fixture;
using bn::test::viewer::Refused;
using bn::test::viewer::Short;
using Op = FakeDisplay::Op;

constexpr const char* kTitle = "End of Moby-Dick";
constexpr const char* kToLastPage = "Back to the last page";
constexpr const char* kToPlace = "Back to where you were";

// The rows of that list.
constexpr std::size_t kLibraryRow = 0;
constexpr std::size_t kBackRow = 1;

// Opens a book of twelve lines at its second page, which is its last.
void OpenAtTheLastPage(Fixture& fixture) {
  fixture.Book("book", {Short(12)}, 700, {}, {}, {.title = "Moby-Dick", .contents = {}});
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kDown);
  ASSERT_EQ(fixture.Where(), "chapter 1 at 9+0");
}

// Opens a book with that last page and many empty chapters after it, and
// presses Down. The viewer has only begun to search for the next page, because
// the search takes several turns. The clock is slow until the test sets its
// step.
void BeginToSearchPastTheLastPage(Fixture& fixture) {
  std::vector<bn::test::BookChapter> chapters(40, {.imported = true, .blocks = {}});
  chapters.front() = Short(12);
  fixture.Book("book", chapters);
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kDown);
  ASSERT_EQ(fixture.Where(), "chapter 1 at 9+0");
  fixture.clock.step = 30'000;
  fixture.Press(Button::kDown);
  fixture.switcher->Tick();
  ASSERT_FALSE(fixture.Said("book: nothing after chapter 1 to show"));
}

bool ShowsTheEnd(const Fixture& fixture) {
  return fixture.viewer->MenuOpen() && fixture.viewer->ShownMenuTitle().starts_with("End of ");
}

TEST(BookViewer, SaysThatTheBookHasEndedAtAPressForwardOnItsLastPage) {
  Fixture fixture;
  OpenAtTheLastPage(fixture);
  const std::size_t refreshes = fixture.display.Count(Op::kRefresh);
  fixture.Go(Button::kDown);
  ASSERT_TRUE(fixture.viewer->MenuOpen()) << fixture.AllLines();
  EXPECT_EQ(fixture.viewer->ShownMenuTitle(), kTitle);
  ASSERT_EQ(fixture.viewer->ShownMenuCount(), 2U);
  EXPECT_EQ(fixture.viewer->ShownMenuLabel(kLibraryRow), "Library");
  EXPECT_EQ(fixture.viewer->ShownMenuLabel(kBackRow), kToLastPage);
  EXPECT_EQ(fixture.viewer->ShownMenuMark(), kLibraryRow);
  EXPECT_EQ(fixture.display.Count(Op::kRefresh), refreshes + 1);
  EXPECT_TRUE(fixture.Said("book: nothing after chapter 1 to show"));
  // More presses forward move the mark, and do not leave the list.
  fixture.Go(Button::kDown);
  EXPECT_EQ(fixture.viewer->ShownMenuMark(), kBackRow);
  fixture.Go(Button::kRight);
  EXPECT_EQ(fixture.viewer->ShownMenuMark(), kLibraryRow);
  EXPECT_TRUE(ShowsTheEnd(fixture));
  EXPECT_EQ(fixture.display.Count(Op::kRefresh), refreshes + 3);
}

TEST(BookViewer, ReturnsFromTheEndOfTheBookToItsLastPageAtEveryPressThatGoesBack) {
  for (const std::vector<Button>& presses : std::vector<std::vector<Button>>{{Button::kUp},
                                                                             {Button::kLeft},
                                                                             {Button::kBack},
                                                                             {Button::kDown, Button::kConfirm},
                                                                             {Button::kDown, Button::kUp}}) {
    Fixture fixture;
    OpenAtTheLastPage(fixture);
    const std::vector<std::uint8_t> levels = fixture.display.shownLevels;
    fixture.Go(Button::kDown);
    ASSERT_TRUE(ShowsTheEnd(fixture)) << fixture.AllLines();
    for (const Button button : presses) {
      fixture.Go(button);
    }
    EXPECT_FALSE(fixture.viewer->MenuOpen()) << static_cast<int>(presses.front());
    EXPECT_EQ(fixture.Where(), "chapter 1 at 9+0");
    EXPECT_TRUE(fixture.display.shownLevels == levels) << static_cast<int>(presses.front());
    fixture.Go(Button::kUp);
    EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
  }
}

TEST(BookViewer, OpensTheLibraryFromTheEndOfTheBookAndComesBackToTheLastPage) {
  Fixture fixture;
  OpenAtTheLastPage(fixture);
  fixture.Go(Button::kDown);
  ASSERT_TRUE(ShowsTheEnd(fixture)) << fixture.AllLines();
  fixture.Go(Button::kConfirm);
  ASSERT_NE(fixture.switcher->Library(), nullptr);
  EXPECT_EQ(fixture.LeftAt("book"), "chapter 1 at 9+0");
  fixture.Go(Button::kBack);
  ASSERT_EQ(fixture.switcher->Library(), nullptr);
  EXPECT_FALSE(fixture.viewer->MenuOpen());
  EXPECT_EQ(fixture.Where(), "chapter 1 at 9+0");
}

TEST(BookViewer, SaysThatTheBookHasEndedWhereNoChapterFollowsTheOneShown) {
  Fixture fixture;
  fixture.Book("book", {Short(2), Short(30)}, 700, {}, {}, {.title = "Moby-Dick", .contents = {}});
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kRight);
  fixture.Go(Button::kDown);
  ASSERT_EQ(fixture.Where(), "chapter 2 at 9+0");
  fixture.Go(Button::kRight);
  ASSERT_TRUE(ShowsTheEnd(fixture)) << fixture.AllLines();
  // The reader pressed Right on a page that is not the book's last.
  EXPECT_EQ(fixture.viewer->ShownMenuLabel(kBackRow), kToPlace);
  fixture.Go(Button::kLeft);
  EXPECT_FALSE(fixture.viewer->MenuOpen());
  EXPECT_EQ(fixture.Where(), "chapter 2 at 9+0");
}

TEST(BookViewer, SaysNothingOfTheEndAtAPressBeforeTheFirstPage) {
  Fixture fixture;
  fixture.Book("book", {Short(2)});
  fixture.Start();
  fixture.Settle();
  const std::size_t refreshes = fixture.display.Count(Op::kRefresh);
  fixture.Go(Button::kUp);
  fixture.Go(Button::kLeft);
  EXPECT_FALSE(fixture.viewer->MenuOpen());
  EXPECT_EQ(fixture.display.Count(Op::kRefresh), refreshes);
  EXPECT_TRUE(fixture.Said("book: nothing before chapter 1 to show"));
}

TEST(BookViewer, SaysThatTheBookHasEndedAfterTheNoteOfALastChapterItCannotShow) {
  Fixture fixture;
  fixture.Book("book", {Short(2), Refused(bn::epub::ImportReason::kNoMemory)});
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kDown);
  ASSERT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kRefused);
  fixture.Go(Button::kDown);
  ASSERT_TRUE(fixture.viewer->MenuOpen()) << fixture.AllLines();
  EXPECT_EQ(fixture.viewer->ShownMenuTitle(), "End of the book");
  fixture.Go(Button::kUp);
  EXPECT_FALSE(fixture.viewer->MenuOpen());
  EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kRefused);
}

TEST(BookViewer, ReadsNothingFromTheCardBeforeThePanelRefreshesToSayThatTheBookHasEnded) {
  Fixture fixture;
  fixture.drawAhead = true;
  fixture.Book("book", {Short(12)}, 700, {}, {},
               {.title = "Moby-Dick", .contents = {{.depth = 0, .document = 0, .id = "", .label = "one"}}});
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kDown);
  ASSERT_EQ(fixture.Where(), "chapter 1 at 9+0");
  const std::size_t reads = fixture.storage.reads.size();
  const std::size_t refreshes = fixture.display.Count(Op::kRefresh);
  // The number of reads before the turn that starts the refresh. In that turn,
  // once the panel is busy, the viewer begins to read the contents.
  std::size_t before = reads;
  fixture.Press(Button::kDown);
  for (int turn = 0; turn < 200000 && fixture.display.Count(Op::kRefresh) == refreshes; ++turn) {
    before = fixture.storage.reads.size();
    fixture.switcher->Tick();
  }
  ASSERT_GT(fixture.display.Count(Op::kRefresh), refreshes);
  EXPECT_EQ(before, reads);
  fixture.Settle();
  EXPECT_TRUE(ShowsTheEnd(fixture)) << fixture.AllLines();
  // The viewer then reads the contents, as it does after it opens the menu.
  EXPECT_GT(fixture.storage.reads.size(), reads);
}

TEST(BookViewer, SleepsWithoutTheEndOfTheBookWhereSleepWasAskedForMeanwhile) {
  Fixture fixture;
  BeginToSearchPastTheLastPage(fixture);
  fixture.viewer->Sleep();
  fixture.clock.step = 10;
  fixture.Settle();
  EXPECT_TRUE(fixture.Said("book: nothing after chapter 1 to show"));
  EXPECT_EQ(fixture.viewer->CurrentState(), BookViewer::State::kAsleep);
  EXPECT_TRUE(fixture.LinesThatBegin("book: menu: ").empty()) << fixture.AllLines();
  EXPECT_EQ(fixture.LeftAt("book"), "chapter 1 at 9+0");
}

// Taps the page at `across` and `down`, in thousandths of the page.
void Tap(Fixture& fixture, std::uint16_t across, std::uint16_t down) {
  fixture.Touch(across, down);
  fixture.Touch(across, down, InputEventKind::kTouchLift);
}

// A height below both rows of the list.
constexpr std::uint16_t kBelowRows = 700;

TEST(BookViewer, TakesTapsAtTheEndOfTheBookByRowAndOnTheLeftAsThePageBefore) {
  Fixture fixture;
  OpenAtTheLastPage(fixture);
  Tap(fixture, 900, kBelowRows);
  fixture.Settle();
  ASSERT_TRUE(ShowsTheEnd(fixture)) << fixture.AllLines();
  // On a page, these taps request the next page. Here they do nothing.
  Tap(fixture, 900, kBelowRows);
  Tap(fixture, 500, kBelowRows);
  fixture.Settle();
  EXPECT_TRUE(ShowsTheEnd(fixture));
  Tap(fixture, 100, kBelowRows);
  fixture.Settle();
  EXPECT_FALSE(fixture.viewer->MenuOpen()) << fixture.AllLines();
  EXPECT_EQ(fixture.Where(), "chapter 1 at 9+0");

  Tap(fixture, 900, kBelowRows);
  fixture.Settle();
  ASSERT_TRUE(ShowsTheEnd(fixture));
  fixture.TouchItem(kBackRow);
  fixture.Settle();
  EXPECT_FALSE(fixture.viewer->MenuOpen());

  Tap(fixture, 900, kBelowRows);
  fixture.Settle();
  ASSERT_TRUE(ShowsTheEnd(fixture));
  fixture.TouchItem(kLibraryRow);
  fixture.Settle();
  EXPECT_NE(fixture.switcher->Library(), nullptr);
}

TEST(BookViewer, SwipesRightFromTheEndOfTheBookToItsLastPage) {
  // The swipe is the first touch, or comes after a tap for the next page.
  for (const bool tapped : {false, true}) {
    Fixture fixture;
    OpenAtTheLastPage(fixture);
    if (tapped) {
      Tap(fixture, 900, kBelowRows);
    } else {
      fixture.Press(Button::kDown);
    }
    fixture.Settle();
    ASSERT_TRUE(ShowsTheEnd(fixture)) << fixture.AllLines();
    fixture.Touch(20, 400);
    fixture.Touch(500, 400, InputEventKind::kTouchMove);
    fixture.Touch(500, 400, InputEventKind::kTouchLift);
    fixture.Settle();
    EXPECT_FALSE(fixture.viewer->MenuOpen()) << tapped;
    EXPECT_EQ(fixture.Where(), "chapter 1 at 9+0");
  }
}

TEST(BookViewer, ChoosesNothingAtTheEndOfTheBookForATapMadeBeforeThePanelShowsIt) {
  Fixture fixture;
  OpenAtTheLastPage(fixture);
  Tap(fixture, 900, kBelowRows);
  fixture.Settle();
  ASSERT_TRUE(ShowsTheEnd(fixture)) << fixture.AllLines();
  const auto row = fixture.viewer->ShownMenuSpots().parts.rows.at(kLibraryRow);
  const auto onBooks = static_cast<std::uint16_t>((((row.top + row.bottom) / 2) * 1000) / fixture.viewer->PageHeight());
  fixture.Go(Button::kBack);
  ASSERT_FALSE(fixture.viewer->MenuOpen());
  // Tap for the next page three times, where the list's first row will be:
  // twice before the refresh that shows the list, and once during it.
  Tap(fixture, 900, onBooks);
  fixture.clock.now += 1000;
  Tap(fixture, 900, onBooks);
  fixture.TickUntilRefreshing();
  Tap(fixture, 900, onBooks);
  fixture.Settle();
  EXPECT_EQ(fixture.switcher->Library(), nullptr);
  EXPECT_TRUE(ShowsTheEnd(fixture)) << fixture.AllLines();
}

TEST(BookViewer, OpensItsMenuFromTheEndOfTheBookAndReturnsToTheLastPageInTheSizeChosenThere) {
  for (const bool bezel : {false, true}) {
    Fixture fixture;
    OpenAtTheLastPage(fixture);
    const std::vector<std::uint8_t> levels = fixture.display.shownLevels;
    fixture.Go(Button::kDown);
    ASSERT_TRUE(ShowsTheEnd(fixture)) << fixture.AllLines();
    if (bezel) {
      fixture.Touch(0, 0, InputEventKind::kBezelTap);
    } else {
      fixture.SwipeDown();
    }
    fixture.Settle();
    ASSERT_TRUE(fixture.viewer->MenuOpen());
    ASSERT_EQ(fixture.viewer->ShownMenuTitle(), "Menu") << fixture.AllLines();
    // Text is the first item for a book without contents, and Size is the
    // second row of its page.
    fixture.Go(Button::kConfirm);
    ASSERT_TRUE(fixture.viewer->TextOpen());
    fixture.Go(Button::kDown);
    fixture.Go(Button::kLeft);
    ASSERT_EQ(fixture.viewer->Size(), 20);
    fixture.Go(Button::kBack);
    fixture.Go(Button::kBack);
    EXPECT_FALSE(fixture.viewer->MenuOpen());
    EXPECT_EQ(fixture.Where(), "chapter 1 at 9+0");
    EXPECT_FALSE(fixture.display.shownLevels == levels);
    fixture.Go(Button::kDown);
    EXPECT_TRUE(ShowsTheEnd(fixture)) << fixture.AllLines();
  }
}

TEST(BookViewer, TakesATapInTheTopLeftCornerAtTheEndOfTheBookOnce) {
  Fixture fixture;
  OpenAtTheLastPage(fixture);
  Tap(fixture, 900, kBelowRows);
  fixture.Settle();
  ASSERT_TRUE(ShowsTheEnd(fixture)) << fixture.AllLines();
  // A swipe from the left edge or from the top edge could begin here.
  Tap(fixture, bn::ui::kSwipeEdge / 2, bn::ui::kSwipeEdge / 2);
  fixture.Settle();
  EXPECT_FALSE(fixture.viewer->MenuOpen());
  EXPECT_EQ(fixture.Where(), "chapter 1 at 9+0");
  Tap(fixture, 100, kBelowRows);
  fixture.Settle();
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
}

TEST(BookViewer, KeepsTheLastPageAsThePlaceWhereTheDeviceSleepsAtTheEndOfTheBook) {
  Fixture fixture;
  OpenAtTheLastPage(fixture);
  fixture.Go(Button::kDown);
  ASSERT_TRUE(ShowsTheEnd(fixture)) << fixture.AllLines();
  fixture.Wait(BookViewer::kSaveAfterUs + 20'000);
  EXPECT_EQ(fixture.LeftAt("book"), "chapter 1 at 9+0");
  fixture.viewer->Sleep();
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->CurrentState(), BookViewer::State::kAsleep);
  EXPECT_EQ(fixture.LeftAt("book"), "chapter 1 at 9+0");
  fixture.StartAgain();
  EXPECT_FALSE(fixture.viewer->MenuOpen());
  EXPECT_EQ(fixture.Where(), "chapter 1 at 9+0");
}

TEST(BookViewer, ShowsTheLastPageAgainAfterThePanelFailsToShowTheEndOfTheBook) {
  Fixture fixture;
  OpenAtTheLastPage(fixture);
  fixture.display.failWrites = true;
  fixture.Go(Button::kDown);
  ASSERT_TRUE(fixture.Said("book: the panel failed: the next press starts it again")) << fixture.AllLines();
  EXPECT_FALSE(fixture.viewer->MenuOpen());
  fixture.display.failWrites = false;
  fixture.Go(Button::kDown);
  EXPECT_FALSE(fixture.viewer->MenuOpen());
  EXPECT_EQ(fixture.Where(), "chapter 1 at 9+0");
  fixture.Go(Button::kDown);
  EXPECT_TRUE(ShowsTheEnd(fixture)) << fixture.AllLines();
}

TEST(BookViewer, ReturnsFromTheEndOfTheBookToItsLastPageWhileTheCardFails) {
  Fixture fixture;
  OpenAtTheLastPage(fixture);
  const std::vector<std::uint8_t> levels = fixture.display.shownLevels;
  fixture.storage.failReads = true;
  fixture.Go(Button::kDown);
  ASSERT_TRUE(ShowsTheEnd(fixture)) << fixture.AllLines();
  fixture.Go(Button::kDown);
  EXPECT_TRUE(ShowsTheEnd(fixture));
  fixture.Go(Button::kBack);
  EXPECT_FALSE(fixture.viewer->MenuOpen());
  EXPECT_EQ(fixture.Where(), "chapter 1 at 9+0");
  EXPECT_TRUE(fixture.display.shownLevels == levels);
}

TEST(BookViewer, ShowsNoEndOfTheBookOnATour) {
  Fixture fixture;
  fixture.Book("a", {Short(2)});
  fixture.tour = true;
  fixture.Start();
  for (int turn = 0; turn < 200000 && !fixture.viewer->TourDone(); ++turn) {
    fixture.display.busy = false;
    fixture.switcher->Tick();
    ASSERT_FALSE(fixture.viewer->MenuOpen());
  }
  EXPECT_TRUE(fixture.viewer->TourDone());
  EXPECT_TRUE(fixture.Said("book: nothing after chapter 1 to show"));
  // After the tour, the buttons work as usual.
  fixture.Settle();
  fixture.Go(Button::kDown);
  EXPECT_TRUE(fixture.viewer->MenuOpen());
}

TEST(BookViewer, OpensTheMenuAskedForWhileItLooksForWhatFollowsTheLastPage) {
  Fixture fixture;
  BeginToSearchPastTheLastPage(fixture);
  fixture.Press(Button::kConfirm);
  fixture.clock.step = 10;
  fixture.Settle();
  EXPECT_TRUE(fixture.Said("book: nothing after chapter 1 to show"));
  // The press came while the page was on the panel, so it opens the menu over
  // the page.
  EXPECT_EQ(fixture.switcher->Library(), nullptr);
  ASSERT_TRUE(fixture.viewer->MenuOpen());
  EXPECT_EQ(fixture.viewer->ShownMenuTitle(), "Menu") << fixture.AllLines();
}

}  // namespace
