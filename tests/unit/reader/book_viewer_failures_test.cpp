#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "display_fakes.h"
#include "epub/bundle.h"
#include "font_image.h"
#include "hw/plane_panel.h"
#include "reader/book_viewer.h"
#include "storage_fakes.h"
#include "stream_fakes.h"
#include "viewer_fixture.h"

// How the viewer handles a failure of the card or the panel.

namespace {

using bn::core::Button;
using bn::core::InputEventKind;
using bn::core::RefreshMode;
using bn::epub::ChapterState;
using bn::reader::BookViewer;
using bn::test::FakeDisplay;
using bn::test::viewer::Fixture;
using bn::test::viewer::kMono;
using bn::test::viewer::kRegular;
using bn::test::viewer::LongChapter;
using bn::test::viewer::SaidAt;
using bn::test::viewer::Short;
using bn::test::viewer::TestFace;
using Op = FakeDisplay::Op;
using State = BookViewer::State;

TEST(BookViewer, FailsOnAFontsImageItCannotUseAndOnAPanelThatDoesNotStart) {
  Fixture bad;
  bad.Book("book", {Short(1)});
  bad.image.assign(64, 0);
  bad.Start();
  EXPECT_EQ(bad.viewer->CurrentState(), State::kFailed);
  EXPECT_TRUE(bad.Said("book: the fonts image is not valid"));
  EXPECT_TRUE(bad.viewer->Resting());

  // An image without a serif or a sans.
  Fixture mono;
  mono.Book("book", {Short(1)});
  mono.image = bn::test::FontImageBytes({TestFace(kMono, kRegular, 30)});
  mono.Start();
  EXPECT_EQ(mono.viewer->CurrentState(), State::kFailed);
  EXPECT_TRUE(mono.Said("book: the fonts image has no regular serif or sans face."));

  Fixture absent;
  absent.Book("book", {Short(1)});
  absent.display.present = false;
  absent.Start();
  EXPECT_EQ(absent.viewer->CurrentState(), State::kFailed);
  EXPECT_TRUE(absent.viewer->Resting());
}

// ---- The card ----

TEST(BookViewer, KeepsThePageShownWhenTheCardFailsToReadAnother) {
  Fixture fixture;
  fixture.Book("book", {LongChapter(), LongChapter()});
  fixture.Start();
  fixture.Settle();
  // The card fails every read, so the viewer cannot open another chapter.
  fixture.storage.failReads = true;
  fixture.Go(Button::kRight);
  EXPECT_EQ(fixture.viewer->CurrentState(), State::kReady);
  EXPECT_TRUE(fixture.Said("could not")) << fixture.AllLines();
  EXPECT_TRUE(fixture.Said("book: the viewer could not read the card: it keeps the page shown")) << fixture.AllLines();
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
  EXPECT_EQ(fixture.viewer->Shown(), 1U);
  // The page shown is the first page of the book, so Up changes nothing.
  fixture.Go(Button::kUp);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
  fixture.storage.failReads = false;
  fixture.Go(Button::kRight);
  EXPECT_EQ(fixture.Where(), "chapter 2 at 0+0");
  EXPECT_EQ(fixture.viewer->Shown(), 2U);
}

TEST(BookViewer, ShowsTheRequestedChapterWhenTheCardFailsOneReadOnTheWay) {
  Fixture fixture;
  fixture.Book("book", {LongChapter(), LongChapter(), LongChapter()});
  fixture.Start();
  fixture.Settle();
  // The card fails only the next read.
  fixture.storage.failReadAfter = 0;
  fixture.Go(Button::kRight);
  ASSERT_EQ(fixture.storage.failReadAfter, -1);
  EXPECT_TRUE(fixture.Said("book: the viewer could not read the card: it searches for the page once more"))
      << fixture.AllLines();
  // The viewer shows the second chapter. It must not skip a chapter that the
  // card failed to read.
  EXPECT_EQ(fixture.Where(), "chapter 2 at 0+0");
  fixture.Wait(BookViewer::kSaveAfterUs + 20'000);
  EXPECT_EQ(fixture.LeftAt("book"), "chapter 2 at 0+0");
}

TEST(BookViewer, KeepsThePageAndItsPlaceWhenTheCardFailsTwiceOnTheWayToAnother) {
  Fixture fixture;
  fixture.Book("book", {LongChapter(), LongChapter(), LongChapter()});
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kDown);
  const std::string where = fixture.Where();
  ASSERT_NE(where, "chapter 1 at 0+0");
  fixture.Wait(BookViewer::kSaveAfterUs + 20'000);
  ASSERT_EQ(fixture.LeftAt("book"), where);
  const std::size_t shown = fixture.viewer->Shown();
  // The card fails the search and the second attempt.
  fixture.storage.failReadAfter = 0;
  fixture.storage.failReadCount = 2;
  fixture.Go(Button::kRight);
  ASSERT_EQ(fixture.storage.failReadAfter, -1);
  EXPECT_TRUE(fixture.Said("book: the viewer could not read the card: it keeps the page shown")) << fixture.AllLines();
  EXPECT_EQ(fixture.Where(), where);
  EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kNone);
  EXPECT_EQ(fixture.viewer->Shown(), shown);
  fixture.Wait(BookViewer::kSaveAfterUs + 20'000);
  EXPECT_EQ(fixture.LeftAt("book"), where);
  // The card works again, and the same press shows the chapter.
  fixture.Go(Button::kRight);
  EXPECT_EQ(fixture.Where(), "chapter 2 at 0+0");
}

TEST(BookViewer, ShowsANoteWhenTheCardFailsWhileThePageIsLaidOutAgainAfterTheMenu) {
  Fixture fixture;
  fixture.Book("book", {LongChapter(), LongChapter()});
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kDown);
  const std::string where = fixture.Where();
  ASSERT_NE(where, "chapter 1 at 0+0");
  fixture.Wait(BookViewer::kSaveAfterUs + 20'000);
  ASSERT_EQ(fixture.LeftAt("book"), where);
  // The reader chooses another size, so the viewer lays out the page again when
  // the menu closes. The panel still shows the menu, and the card fails every
  // read.
  fixture.storage.failReads = true;
  ASSERT_TRUE(fixture.ChooseText("Size", "Small"));
  EXPECT_FALSE(fixture.viewer->MenuOpen());
  EXPECT_TRUE(fixture.Said("book: the viewer could not read the card: it searches for the page once more"))
      << fixture.AllLines();
  EXPECT_FALSE(fixture.viewer->HasPage());
  EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kBookNotOpened);
  EXPECT_EQ(fixture.viewer->WhyNotOpened(), BookViewer::NotOpened::kPageNotRead);
  EXPECT_EQ(fixture.viewer->NoteTitle(), "This page cannot be shown");
  EXPECT_EQ(fixture.viewer->NoteText(),
            "The device could not read the book from the memory card. Open and close the menu to try again.");
  fixture.storage.failReads = false;
  EXPECT_EQ(fixture.LeftAt("book"), where);
  // The card works again. When the menu closes on the note, the viewer opens
  // the book where the reader left it. The page is in the new size, and begins
  // with the line that holds the saved place.
  fixture.Go(Button::kConfirm);
  fixture.Go(Button::kBack);
  EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kNone);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+80");
}

TEST(BookViewer, OpensTheBookAgainWhereItWasLeftFromACardTakenOutAndPutBack) {
  Fixture fixture;
  fixture.Book("book", {LongChapter(), LongChapter()});
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kDown);
  const std::string where = fixture.Where();
  ASSERT_NE(where, "chapter 1 at 0+0");
  fixture.Wait(BookViewer::kSaveAfterUs + 20'000);
  ASSERT_EQ(fixture.LeftAt("book"), where);
  // The card is out when the menu closes on a new size, so the viewer cannot
  // lay out the page again.
  fixture.storage.TakeOut();
  ASSERT_TRUE(fixture.ChooseText("Size", "Small"));
  EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kBookNotOpened);
  EXPECT_EQ(fixture.viewer->WhyNotOpened(), BookViewer::NotOpened::kPageNotRead);
  // Someone puts the card back. When the menu closes on the note, the viewer
  // finds the card, and opens the book where the reader left it, in the new
  // size.
  fixture.storage.PutBack();
  fixture.Go(Button::kConfirm);
  fixture.Go(Button::kBack);
  EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kNone) << fixture.AllLines();
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+80");
}

// Returns how often the drawer logged that it could not read a chapter again.
std::size_t NotDrawn(const Fixture& fixture) {
  return fixture.LinesThatBegin("book: the drawer could not read chapter ").size();
}

TEST(BookViewer, ShowsEachPageWholeWhereTheCardFailsTheFirstReadAfterEachPress) {
  // The same book on a card that does not fail.
  Fixture reference;
  reference.Book("book", {LongChapter(), LongChapter()});
  reference.Start();
  reference.Settle();
  Fixture fixture;
  fixture.Book("book", {LongChapter(), LongChapter()});
  fixture.Start();
  fixture.Settle();
  for (int page = 0; page < 60; ++page) {
    reference.Go(Button::kDown);
    fixture.storage.failReadAfter = 0;
    fixture.Go(Button::kDown);
    fixture.storage.failReadAfter = -1;
    ASSERT_EQ(fixture.Where(), reference.Where()) << "page " << page << "\n" << fixture.AllLines();
    ASSERT_EQ(fixture.viewer->Shown(), reference.viewer->Shown()) << "page " << page;
    ASSERT_EQ(fixture.display.shown, reference.display.shown) << "page " << page << "\n" << fixture.AllLines();
  }
  // Some of these reads were the drawer's, after the finder had found the page.
  EXPECT_GE(NotDrawn(fixture), 2U);
  EXPECT_FALSE(fixture.Said("it keeps the page shown")) << fixture.AllLines();
}

TEST(BookViewer, KeepsThePageShownWhereTheCardFailsToDrawAnotherTwice) {
  int kept = 0;
  int drawnTwice = 0;
  for (int between = 0; between < 100; ++between) {
    Fixture reference;
    reference.Book("book", {LongChapter(), LongChapter()});
    reference.Start();
    reference.Settle();
    Fixture fixture;
    fixture.Book("book", {LongChapter(), LongChapter()});
    fixture.Start();
    fixture.Settle();
    // Turn pages until the card fails a read of the drawer.
    for (int page = 0; page < 60 && NotDrawn(fixture) == 0; ++page) {
      reference.Go(Button::kDown);
      fixture.Settle();
      const std::string where = fixture.Where();
      const std::vector<std::uint8_t> image = fixture.display.shown;
      const std::size_t shown = fixture.viewer->Shown();
      fixture.storage.readsFailed = 0;
      fixture.storage.failReadAfter = 0;
      fixture.Press(Button::kDown);
      for (int turn = 0; turn < 1000 && fixture.storage.readsFailed == 0 && fixture.viewer->Shown() == shown; ++turn) {
        fixture.display.busy = false;
        fixture.switcher->Tick();
      }
      fixture.storage.failReadAfter = NotDrawn(fixture) == 0 ? -1 : between;
      fixture.Settle();
      fixture.storage.failReadAfter = -1;
      if (NotDrawn(fixture) == 0) {
        continue;
      }
      if (fixture.viewer->Shown() != shown) {
        // The second attempt succeeded.
        EXPECT_EQ(fixture.Where(), reference.Where());
        EXPECT_EQ(fixture.display.shown, reference.display.shown);
        EXPECT_GE(kept, 1);
        EXPECT_GE(drawnTwice, 1);
        return;
      }
      // The panel still shows the previous page, and no part of the requested
      // page.
      ++kept;
      drawnTwice += NotDrawn(fixture) == 2 ? 1 : 0;
      EXPECT_EQ(fixture.storage.readsFailed, 2) << fixture.AllLines();
      EXPECT_TRUE(fixture.Said("book: the viewer could not read the card: it keeps the page shown"))
          << fixture.AllLines();
      EXPECT_EQ(fixture.Where(), where);
      EXPECT_EQ(fixture.display.shown, image);
      EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kNone);
      // The next press shows the whole page.
      fixture.Go(Button::kDown);
      EXPECT_EQ(fixture.Where(), reference.Where()) << fixture.AllLines();
      EXPECT_EQ(fixture.display.shown, reference.display.shown) << "after " << between << " reads";
    }
  }
  ADD_FAILURE() << "the second try never succeeded";
}

TEST(BookViewer, ShowsANoteWhereTheCardFailsToDrawTheFirstPageOfABook) {
  Fixture fixture;
  fixture.Book("book", {LongChapter(), LongChapter()});
  fixture.Start();
  // Run the loop until the viewer has found the page. It draws the page next.
  for (int turn = 0; turn < 100000 && !fixture.viewer->HasPage(); ++turn) {
    fixture.display.busy = false;
    fixture.switcher->Tick();
  }
  ASSERT_TRUE(fixture.viewer->HasPage());
  ASSERT_EQ(fixture.viewer->Shown(), 0U);
  fixture.storage.failReads = true;
  fixture.Settle();
  ASSERT_GE(NotDrawn(fixture), 1U) << fixture.AllLines();
  EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kBookNotOpened) << fixture.AllLines();
  EXPECT_FALSE(fixture.viewer->HasPage());
  fixture.storage.failReads = false;
  fixture.Go(Button::kConfirm);
  fixture.Go(Button::kBack);
  EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kNone) << fixture.AllLines();
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
}

// Opens a book at its second chapter, once for each read that this needs, and
// makes the card fail `count` reads, beginning with that read. After each
// opening, calls `opened` with the fixture and the number of reads that
// succeeded first. Returns how many of the openings had a failed read.
template <typename Opened>
std::size_t FailEachReadOfOpeningABook(int count, Opened opened) {
  std::size_t failed = 0;
  for (int after = 0; after < 1000; ++after) {
    Fixture fixture;
    fixture.Book("book", {LongChapter(), LongChapter(), LongChapter()});
    fixture.Start();
    fixture.Settle();
    fixture.Go(Button::kRight);
    fixture.Wait(BookViewer::kSaveAfterUs + 20'000);
    EXPECT_EQ(fixture.LeftAt("book"), "chapter 2 at 0+0");
    fixture.Stop();
    fixture.sink.received.clear();
    fixture.storage.failReadAfter = after;
    fixture.storage.failReadCount = count;
    fixture.Start();
    fixture.Settle();
    const bool read = fixture.storage.readsFailed == 0;
    // The card works from here on.
    fixture.storage.failReadAfter = -1;
    fixture.storage.failReadCount = 1;
    if (read) {
      // The opening needed no more reads than succeeded.
      EXPECT_EQ(fixture.Where(), "chapter 2 at 0+0");
      return failed;
    }
    ++failed;
    opened(fixture, after);
  }
  ADD_FAILURE() << "the book never opened without a failed read";
  return failed;
}

TEST(BookViewer, OpensABookWhereItWasLeftWhenTheCardFailsOneRead) {
  std::size_t notOpened = 0;
  const std::size_t failed = FailEachReadOfOpeningABook(1, [&notOpened](Fixture& fixture, int after) {
    if (fixture.viewer->HasPage()) {
      EXPECT_EQ(fixture.Where(), "chapter 2 at 0+0") << "after " << after << " reads\n" << fixture.AllLines();
    } else {
      ++notOpened;
    }
    // The saved place stays, whatever the viewer shows.
    fixture.Wait(BookViewer::kSaveAfterUs + 20'000);
    EXPECT_EQ(fixture.LeftAt("book"), "chapter 2 at 0+0") << "after " << after << " reads\n" << fixture.AllLines();
  });
  // At least the place file, the chapter's record, the chapter's segment, and
  // the blocks of its page.
  EXPECT_GE(failed, 4U);
  EXPECT_LT(notOpened, failed);
}

TEST(BookViewer, SavesNoPlaceOverOneThatTheCardFailedToRead) {
  std::size_t fromStart = 0;
  FailEachReadOfOpeningABook(2, [&fromStart](Fixture& fixture, int after) {
    fixture.Wait(BookViewer::kSaveAfterUs + 20'000);
    EXPECT_EQ(fixture.LeftAt("book"), "chapter 2 at 0+0") << "after " << after << " reads\n" << fixture.AllLines();
    if (!fixture.Said("book: the shelf could not read where it was left")) {
      return;
    }
    // The viewer opened the book at its start, and saved no place for that
    // page. It saves the place of the next page that the reader turns to.
    ++fromStart;
    EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0") << "after " << after << " reads\n" << fixture.AllLines();
    fixture.Go(Button::kDown);
    const std::string where = fixture.Where();
    EXPECT_NE(where, "chapter 1 at 0+0");
    fixture.Wait(BookViewer::kSaveAfterUs + 20'000);
    EXPECT_EQ(fixture.LeftAt("book"), where) << "after " << after << " reads\n" << fixture.AllLines();
  });
  EXPECT_GE(fromStart, 1U);
}

// ---- The panel ----

TEST(BookViewer, StartsThePanelAgainAtThePressAfterItFailsAndShowsThePageThatWasOnItsWay) {
  Fixture fixture;
  fixture.Book("book", {LongChapter(), LongChapter()});
  fixture.Start();
  fixture.Settle();
  ASSERT_EQ(fixture.viewer->Shown(), 1U);

  // The panel accepts no rows of the next page, and fails.
  fixture.display.failWrites = true;
  fixture.Go(Button::kDown);
  const std::string after = fixture.Where();
  ASSERT_NE(after, "chapter 1 at 0+0");
  EXPECT_EQ(fixture.viewer->CurrentState(), State::kReady);
  EXPECT_FALSE(fixture.viewer->Resting());
  EXPECT_FALSE(fixture.viewer->WorkWaiting());
  EXPECT_EQ(fixture.viewer->Shown(), 1U);
  EXPECT_EQ(fixture.display.Count(Op::kStop), 1U);
  EXPECT_TRUE(fixture.Said("book: the panel failed: the next press starts it again")) << fixture.AllLines();
  // The viewer saves no place for a page that it did not show.
  fixture.Wait(BookViewer::kSaveAfterUs + 20'000);
  EXPECT_NE(fixture.LeftAt("book"), after);

  // The next press of any button starts the panel again, and shows the pending
  // page with a full refresh.
  fixture.display.failWrites = false;
  const std::size_t starts = fixture.display.Count(Op::kStart);
  // A hold does not restart the panel, because the reader pressed the button
  // before the failure.
  fixture.Send(Button::kRight, InputEventKind::kHold);
  fixture.Settle();
  EXPECT_EQ(fixture.display.Count(Op::kStart), starts);
  fixture.Go(Button::kRight);
  EXPECT_TRUE(fixture.Said("book: the panel started again")) << fixture.AllLines();
  EXPECT_EQ(fixture.display.Count(Op::kStart), starts + 1);
  EXPECT_EQ(fixture.viewer->Shown(), 2U);
  EXPECT_EQ(fixture.Where(), after);
  EXPECT_EQ(fixture.Refreshes().back(), RefreshMode::kFull);
  fixture.Wait(BookViewer::kSaveAfterUs + 20'000);
  EXPECT_EQ(fixture.LeftAt("book"), after);

  fixture.Go(Button::kDown);
  EXPECT_EQ(fixture.viewer->Shown(), 3U);
  EXPECT_NE(fixture.Where(), after);
  EXPECT_EQ(fixture.Refreshes().back(), RefreshMode::kFast);
}

TEST(BookViewer, StartsThePanelAgainAtThePressAfterARefreshThatNeverBegan) {
  Fixture reference;
  reference.Book("book", {LongChapter(), LongChapter()});
  reference.Start();
  reference.Settle();
  reference.Go(Button::kDown);

  Fixture fixture;
  fixture.Book("book", {LongChapter(), LongChapter()});
  fixture.Start();
  fixture.Settle();
  // The press requests a refresh, but the controller does not begin it.
  fixture.display.beginsNoRefresh = true;
  const std::uint64_t pressed = fixture.clock.now;
  fixture.Go(Button::kDown);
  EXPECT_LT(fixture.clock.now - pressed, bn::hw::kLongestBusyUs);
  EXPECT_TRUE(fixture.Said("book: the panel failed: the next press starts it again")) << fixture.AllLines();
  EXPECT_EQ(fixture.display.Count(Op::kStop), 1U);
  EXPECT_EQ(fixture.viewer->Shown(), 1U);

  fixture.display.beginsNoRefresh = false;
  fixture.Go(Button::kDown);
  EXPECT_TRUE(fixture.Said("book: the panel started again")) << fixture.AllLines();
  EXPECT_EQ(fixture.viewer->Shown(), 2U);
  EXPECT_EQ(fixture.Where(), reference.Where());
  EXPECT_EQ(fixture.Refreshes().back(), RefreshMode::kFull);
}

TEST(BookViewer, StartsThePanelAgainAtOnceForAPressMadeWhileARefreshNeverEnded) {
  Fixture reference;
  reference.Book("book", {LongChapter(), LongChapter()});
  reference.Start();
  reference.Settle();
  reference.Go(Button::kDown);

  Fixture fixture;
  fixture.Book("book", {LongChapter(), LongChapter()});
  fixture.Start();
  fixture.Settle();
  // The refresh of the next page begins, but the panel never reports its end.
  fixture.Press(Button::kDown);
  fixture.TickUntilRefreshing();
  ASSERT_TRUE(fixture.display.busy);
  // The reader presses again, because nothing happens.
  fixture.Press(Button::kDown);
  fixture.TickWhileBusy();
  EXPECT_EQ(fixture.viewer->Shown(), 1U);
  // After the time limit, the panel's driver stops the controller. The press
  // that waited starts the panel again.
  fixture.clock.now += bn::hw::PlanePanel::kGiveUpUs;
  fixture.TickWhileBusy();
  fixture.Settle();
  EXPECT_EQ(fixture.display.Count(Op::kStop), 1U);
  EXPECT_TRUE(fixture.Said("book: the panel failed: the next press starts it again")) << fixture.AllLines();
  EXPECT_TRUE(fixture.Said("book: the panel started again")) << fixture.AllLines();
  EXPECT_EQ(fixture.viewer->Shown(), 2U);
  EXPECT_EQ(fixture.Where(), reference.Where());
  EXPECT_EQ(fixture.Refreshes().back(), RefreshMode::kFull);
}

TEST(BookViewer, StartsThePanelAgainWhenAFingerOnTheTopEdgeLiftsAfterThePanelFailed) {
  Fixture reference;
  reference.Book("book", {LongChapter(), LongChapter()});
  reference.Start();
  reference.Settle();
  reference.Go(Button::kDown);

  Fixture fixture;
  fixture.Book("book", {LongChapter(), LongChapter()});
  fixture.Start();
  fixture.Settle();
  // A finger lands on the top edge during the refresh of the next page.
  fixture.Press(Button::kDown);
  fixture.TickUntilRefreshing();
  ASSERT_TRUE(fixture.display.busy);
  fixture.Touch(900, 20);
  // The panel never reports the end of the refresh, so its driver stops it.
  fixture.TickWhileBusy();
  fixture.clock.now += bn::hw::PlanePanel::kGiveUpUs;
  fixture.TickWhileBusy();
  fixture.Settle();
  ASSERT_TRUE(fixture.Said("book: the panel failed: the next press starts it again")) << fixture.AllLines();
  EXPECT_FALSE(fixture.Said("book: the panel started again")) << fixture.AllLines();
  // When the finger lifts, the viewer starts the panel again and shows the
  // pending page. It turns no further page.
  fixture.Touch(900, 20, InputEventKind::kTouchLift);
  fixture.Settle();
  EXPECT_TRUE(fixture.Said("book: the panel started again")) << fixture.AllLines();
  EXPECT_EQ(fixture.viewer->Shown(), 2U);
  EXPECT_EQ(fixture.Where(), reference.Where());
}

TEST(BookViewer, LaysThePageOutAgainAtTheSizeChosenWhenThePanelFailsWithTheMenuOpen) {
  // The page after the reader has closed the menu with Back: the one that holds
  // the start of the third page, in the serif at 20.
  Fixture reference;
  reference.Book("book", {LongChapter(), LongChapter()});
  reference.Start();
  reference.Settle();
  reference.Go(Button::kDown);
  reference.Go(Button::kDown);
  const std::string place = reference.Where();
  ASSERT_TRUE(reference.ChooseText("Size", "Small"));

  Fixture fixture;
  fixture.Book("book", {LongChapter(), LongChapter()});
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kDown);
  fixture.Go(Button::kDown);
  ASSERT_EQ(fixture.Where(), place);
  ASSERT_EQ(fixture.viewer->Size(), 30);
  ASSERT_TRUE(fixture.ChooseText("Size", "Small", true));
  ASSERT_TRUE(fixture.viewer->MenuOpen());
  ASSERT_EQ(fixture.viewer->Size(), 20);
  const std::size_t shown = fixture.viewer->Shown();

  // The mark moves, but the panel fails to show the menu again.
  fixture.display.failWrites = true;
  fixture.Go(Button::kDown);
  EXPECT_TRUE(fixture.Said("book: the panel failed: the next press starts it again")) << fixture.AllLines();
  EXPECT_FALSE(fixture.viewer->MenuOpen());
  EXPECT_TRUE(fixture.Said("book: the menu is closed")) << fixture.AllLines();
  EXPECT_EQ(fixture.viewer->Shown(), shown);

  // The next press shows the page in the new size, and not the menu.
  fixture.display.failWrites = false;
  fixture.Go(Button::kDown);
  EXPECT_TRUE(fixture.Said("book: the panel started again")) << fixture.AllLines();
  EXPECT_FALSE(fixture.viewer->MenuOpen());
  EXPECT_EQ(fixture.viewer->Shown(), shown + 1);
  EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kNone);
  EXPECT_EQ(fixture.viewer->Size(), 20);
  EXPECT_EQ(fixture.Where(), reference.Where());
  // A page has more lines in the serif at 20 than the nine lines at 30.
  EXPECT_GT(fixture.viewer->Lines().size(), 9U);
}

TEST(BookViewer, KeepsAChoiceMadeOnTheTextPageWhenThePanelFailsToShowIt) {
  Fixture fixture;
  fixture.Book("book", {LongChapter(), LongChapter()});
  fixture.Start();
  fixture.Settle();
  ASSERT_TRUE(fixture.Choose({"Text"}, true));
  ASSERT_EQ(fixture.viewer->Size(), 30);
  // Right chooses the sans, and the viewer uses it when it draws the Text
  // page again. During the refresh, the reader marks Size and lowers it.
  fixture.Press(Button::kRight);
  fixture.TickUntilRefreshing();
  ASSERT_TRUE(fixture.display.busy);
  fixture.Press(Button::kDown);
  fixture.Press(Button::kLeft);
  ASSERT_EQ(fixture.viewer->Size(), 30);
  // The refresh never ends, so the driver stops the panel. The viewer then
  // closes the menu and applies the chosen size.
  fixture.clock.now += bn::hw::PlanePanel::kGiveUpUs;
  fixture.TickWhileBusy();
  ASSERT_TRUE(fixture.Said("book: the panel failed: the next press starts it again")) << fixture.AllLines();
  EXPECT_FALSE(fixture.viewer->MenuOpen());
  EXPECT_EQ(fixture.viewer->Size(), 20);
  const std::size_t laidOut = fixture.LinesThatBegin("book: laid out in the ").size();

  // The press that starts the panel again shows the page in that size.
  fixture.Go(Button::kDown);
  EXPECT_TRUE(fixture.Said("book: the panel started again")) << fixture.AllLines();
  EXPECT_FALSE(fixture.viewer->MenuOpen());
  EXPECT_EQ(fixture.viewer->Size(), 20);
  EXPECT_EQ(fixture.viewer->Role(), bn::draw::FaceRole::kSans);
  // No choice is left to apply, so neither the menu nor sleep makes the viewer
  // lay out text again.
  ASSERT_TRUE(fixture.Choose({"Text"}, true));
  fixture.Go(Button::kBack);
  fixture.Go(Button::kBack);
  fixture.viewer->Sleep();
  fixture.Settle();
  EXPECT_EQ(fixture.LinesThatBegin("book: laid out in the ").size(), laidOut) << fixture.AllLines();
}

TEST(BookViewer, TriesToStartThePanelAgainAtEachPressUntilItStarts) {
  Fixture fixture;
  fixture.Book("book", {LongChapter(), LongChapter()});
  fixture.Start();
  fixture.Settle();
  fixture.display.failWrites = true;
  fixture.Go(Button::kDown);
  ASSERT_TRUE(fixture.Said("book: the panel failed: the next press starts it again")) << fixture.AllLines();
  fixture.display.failWrites = false;
  fixture.display.present = false;
  fixture.Go(Button::kDown);
  EXPECT_TRUE(fixture.Said("book: the panel did not start again: the next press tries again")) << fixture.AllLines();
  EXPECT_EQ(fixture.viewer->CurrentState(), State::kReady);
  EXPECT_FALSE(fixture.viewer->WorkWaiting());
  EXPECT_EQ(fixture.viewer->Shown(), 1U);
  // The viewer waits for a press.
  fixture.Wait(BookViewer::kSaveAfterUs + 20'000);
  EXPECT_FALSE(fixture.Said("book: the panel started again")) << fixture.AllLines();
  fixture.display.present = true;
  fixture.Go(Button::kDown);
  EXPECT_TRUE(fixture.Said("book: the panel started again")) << fixture.AllLines();
  EXPECT_EQ(fixture.viewer->Shown(), 2U);
  EXPECT_NE(fixture.Where(), "chapter 1 at 0+0");
}

TEST(BookViewer, SleepsWithThePanelDownAndKeepsThePlaceOfThePageShown) {
  Fixture fixture;
  fixture.Book("book", {LongChapter(), LongChapter()});
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kDown);
  const std::string where = fixture.Where();
  ASSERT_NE(where, "chapter 1 at 0+0");
  fixture.display.failWrites = true;
  fixture.Go(Button::kDown);
  ASSERT_TRUE(fixture.Said("book: the panel failed: the next press starts it again")) << fixture.AllLines();
  // While the panel is down, the viewer still saves the place of the page shown
  // when the save is due.
  fixture.Wait(BookViewer::kSaveAfterUs + 20'000);
  EXPECT_EQ(fixture.LeftAt("book"), where);
  // The viewer has no working panel to put to sleep.
  const std::size_t sleeps = fixture.display.Count(Op::kSleep);
  fixture.viewer->Sleep();
  EXPECT_TRUE(fixture.viewer->WorkWaiting());
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->CurrentState(), State::kAsleep);
  EXPECT_TRUE(fixture.viewer->Resting());
  EXPECT_EQ(fixture.display.Count(Op::kSleep), sleeps);
  EXPECT_TRUE(fixture.Said("book: the panel is down: the device sleeps without it")) << fixture.AllLines();
  EXPECT_EQ(fixture.LeftAt("book"), where);
}

TEST(BookViewer, FinishesAnImportWhoseNoteThePanelFailedToShowAndShowsItsPageAtTheNextPress) {
  Fixture fixture;
  fixture.giveUpMemory = true;
  fixture.EpubBook("book", "/books/book.epub", 2, 12, {0});
  fixture.Start();
  fixture.Settle();
  // The import takes seconds, so the viewer shows a note about it, but the
  // panel fails.
  fixture.clock.step = 100'000;
  fixture.display.failWrites = true;
  fixture.Go(Button::kRight);
  const std::size_t failed = SaidAt(fixture, "book: the panel failed: the next press starts it again");
  const std::size_t noted = SaidAt(
      fixture, "book: chapter 2: importing it is taking a while: the viewer shows the note that it is being imported");
  EXPECT_LT(noted, failed) << fixture.AllLines();
  EXPECT_LT(failed, fixture.Lines().size()) << fixture.AllLines();
  // The viewer finishes the import nevertheless.
  EXPECT_EQ(fixture.StateOf("book", 1), ChapterState::kWhole);
  EXPECT_EQ(fixture.viewer->CurrentState(), State::kReady);
  EXPECT_EQ(fixture.viewer->Shown(), 1U);
  EXPECT_EQ(fixture.LinesThatBegin("book: the panel failed").size(), 1U) << fixture.AllLines();
  fixture.display.failWrites = false;
  fixture.Go(Button::kDown);
  EXPECT_TRUE(fixture.Said("book: the panel started again")) << fixture.AllLines();
  EXPECT_EQ(fixture.viewer->Shown(), 2U);
  EXPECT_EQ(fixture.Where(), "chapter 2 at 0+0");
  EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kNone);
}

}  // namespace
