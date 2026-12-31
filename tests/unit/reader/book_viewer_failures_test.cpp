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

// What the book viewer does when the card or the panel fails.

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

  // An image with nothing to read in.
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
  // The card now reads nothing, so the viewer can open no other chapter.
  fixture.storage.failReads = true;
  fixture.Go(Button::kRight);
  EXPECT_EQ(fixture.viewer->CurrentState(), State::kReady);
  EXPECT_TRUE(fixture.Said("could not")) << fixture.AllLines();
  EXPECT_TRUE(fixture.Said("book: the viewer could not read the card: it keeps the page shown")) << fixture.AllLines();
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
  EXPECT_EQ(fixture.viewer->Shown(), 1U);
  // The viewer cannot lay out the page far down the first chapter either, and
  // there is no chapter before it to show in its place.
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
  // The card fails the next read, and no other.
  fixture.storage.failReadAfter = 0;
  fixture.Go(Button::kRight);
  ASSERT_EQ(fixture.storage.failReadAfter, -1);
  EXPECT_TRUE(fixture.Said("book: the viewer could not read the card: it searches for the page once more"))
      << fixture.AllLines();
  // The second chapter, not the third: the viewer skips no chapter because
  // the card failed to read it.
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
  // The card fails the next two reads: the search, and the second attempt.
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
  // The card reads again, and the same press shows the chapter.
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
  // The reader chooses another size, so the viewer lays the page out again
  // when the menu closes. The panel shows the menu then, and the card reads
  // nothing.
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
  // The place saved stays.
  fixture.storage.failReads = false;
  EXPECT_EQ(fixture.LeftAt("book"), where);
  // The card reads again, and closing the menu on the note opens the book
  // where it was left: in the new size, at the line that holds the place.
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
  // lay the page out again.
  fixture.storage.TakeOut();
  ASSERT_TRUE(fixture.ChooseText("Size", "Small"));
  EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kBookNotOpened);
  EXPECT_EQ(fixture.viewer->WhyNotOpened(), BookViewer::NotOpened::kPageNotRead);
  // Someone puts the card back. Closing the menu on the note finds the card,
  // and opens the book where it was left, in the new size.
  fixture.storage.PutBack();
  fixture.Go(Button::kConfirm);
  fixture.Go(Button::kBack);
  EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kNone) << fixture.AllLines();
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+80");
}

// How often the drawer logged that it could not read a chapter again.
std::size_t NotDrawn(const Fixture& fixture) {
  return fixture.LinesThatBegin("book: the drawer could not read chapter ").size();
}

TEST(BookViewer, ShowsEachPageWholeWhereTheCardFailsTheFirstReadAfterEachPress) {
  // The same book, on a card that fails nothing.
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
  // Some of the reads were the drawer's, after the finder had found the page.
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
    // To a page that the card fails to draw.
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
        // The second try read all that it needed.
        EXPECT_EQ(fixture.Where(), reference.Where());
        EXPECT_EQ(fixture.display.shown, reference.display.shown);
        EXPECT_GE(kept, 1);
        EXPECT_GE(drawnTwice, 1);
        return;
      }
      // The panel shows the page before still, and nothing of the other page.
      ++kept;
      drawnTwice += NotDrawn(fixture) == 2 ? 1 : 0;
      EXPECT_EQ(fixture.storage.readsFailed, 2) << fixture.AllLines();
      EXPECT_TRUE(fixture.Said("book: the viewer could not read the card: it keeps the page shown"))
          << fixture.AllLines();
      EXPECT_EQ(fixture.Where(), where);
      EXPECT_EQ(fixture.display.shown, image);
      EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kNone);
      // The next press shows the page whole.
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
  // Until the viewer has found the page, which it then draws.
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

// Opens a book that was left in its second chapter, once for each read that
// opening it makes, with the card failing `count` reads from that one. After
// each, `opened` checks the viewer, which is given how many reads succeeded
// first. Returns how many times the card failed a read.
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
    // A new start over the same card.
    fixture.Stop();
    fixture.sink.received.clear();
    fixture.storage.failReadAfter = after;
    fixture.storage.failReadCount = count;
    fixture.Start();
    fixture.Settle();
    const bool read = fixture.storage.readsFailed == 0;
    // The card reads everything from here on.
    fixture.storage.failReadAfter = -1;
    fixture.storage.failReadCount = 1;
    if (read) {
      // Opening the book made no more reads than succeeded.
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
    // Whatever the viewer shows, the place saved stays.
    fixture.Wait(BookViewer::kSaveAfterUs + 20'000);
    EXPECT_EQ(fixture.LeftAt("book"), "chapter 2 at 0+0") << "after " << after << " reads\n" << fixture.AllLines();
  });
  // The place's file, the chapter's record, the chapter's segment, and the
  // blocks of its page, at the least.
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
    // page. It saves the place of a page that the reader turns to.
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

  // The panel accepts no rows of the page after, and fails.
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
  // The viewer saves no place for the page that it did not show.
  fixture.Wait(BookViewer::kSaveAfterUs + 20'000);
  EXPECT_NE(fixture.LeftAt("book"), after);

  // The next press, whatever its button, starts the panel again and shows the
  // page that was on its way, with a full refresh.
  fixture.display.failWrites = false;
  const std::size_t starts = fixture.display.Count(Op::kStart);
  fixture.Go(Button::kRight);
  EXPECT_TRUE(fixture.Said("book: the panel started again")) << fixture.AllLines();
  EXPECT_EQ(fixture.display.Count(Op::kStart), starts + 1);
  EXPECT_EQ(fixture.viewer->Shown(), 2U);
  EXPECT_EQ(fixture.Where(), after);
  EXPECT_EQ(fixture.Refreshes().back(), RefreshMode::kFull);
  fixture.Wait(BookViewer::kSaveAfterUs + 20'000);
  EXPECT_EQ(fixture.LeftAt("book"), after);

  // Then the buttons work as before.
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
  // The viewer has written the page after ahead, so the press asks for its
  // refresh at once, and the controller does not begin it.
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
  // The refresh of the page after begins, and the panel never reports its end.
  fixture.Press(Button::kDown);
  fixture.TickUntilRefreshing();
  ASSERT_TRUE(fixture.display.busy);
  // The reader presses again, and sees nothing happen.
  fixture.Press(Button::kDown);
  fixture.TickWhileBusy();
  EXPECT_EQ(fixture.viewer->Shown(), 1U);
  // Once the panel gives up, it stops its controller, and the press that
  // waited starts it again.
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
  // The refresh of the page after begins, and a finger lands on the top edge
  // while it is on its way.
  fixture.Press(Button::kDown);
  fixture.TickUntilRefreshing();
  ASSERT_TRUE(fixture.display.busy);
  fixture.Touch(900, 20);
  // The panel never reports the refresh's end, and gives up.
  fixture.TickWhileBusy();
  fixture.clock.now += bn::hw::PlanePanel::kGiveUpUs;
  fixture.TickWhileBusy();
  fixture.Settle();
  ASSERT_TRUE(fixture.Said("book: the panel failed: the next press starts it again")) << fixture.AllLines();
  EXPECT_FALSE(fixture.Said("book: the panel started again")) << fixture.AllLines();
  // The finger lifts: it starts the panel again, which shows the page that
  // was on its way, and turns no page more.
  fixture.Touch(900, 20, InputEventKind::kTouchLift);
  fixture.Settle();
  EXPECT_TRUE(fixture.Said("book: the panel started again")) << fixture.AllLines();
  EXPECT_EQ(fixture.viewer->Shown(), 2U);
  EXPECT_EQ(fixture.Where(), reference.Where());
}

TEST(BookViewer, LaysThePageOutAgainAtTheSizeChosenWhenThePanelFailsWithTheMenuOpen) {
  // The page about the place two pages in, at the serif at 20, as closing the
  // menu with Back lays it out.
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
  // The reader chooses a size, and the menu stays open.
  ASSERT_TRUE(fixture.ChooseText("Size", "Small", true));
  ASSERT_TRUE(fixture.viewer->MenuOpen());
  ASSERT_EQ(fixture.viewer->Size(), 20);
  const std::size_t shown = fixture.viewer->Shown();

  // The panel fails to show the menu with its mark moved.
  fixture.display.failWrites = true;
  fixture.Go(Button::kDown);
  EXPECT_TRUE(fixture.Said("book: the panel failed: the next press starts it again")) << fixture.AllLines();
  EXPECT_FALSE(fixture.viewer->MenuOpen());
  EXPECT_TRUE(fixture.Said("book: the menu is closed")) << fixture.AllLines();
  EXPECT_EQ(fixture.viewer->Shown(), shown);

  // The next press shows the page laid out at the size chosen, not the menu.
  fixture.display.failWrites = false;
  fixture.Go(Button::kDown);
  EXPECT_TRUE(fixture.Said("book: the panel started again")) << fixture.AllLines();
  EXPECT_FALSE(fixture.viewer->MenuOpen());
  EXPECT_EQ(fixture.viewer->Shown(), shown + 1);
  EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kNone);
  EXPECT_EQ(fixture.viewer->Size(), 20);
  EXPECT_EQ(fixture.Where(), reference.Where());
  // The serif at 20 sets more lines to the page than the serif at 30's nine.
  EXPECT_GT(fixture.viewer->Lines().size(), 9U);
}

TEST(BookViewer, KeepsAChoiceMadeOnTheTextPageWhenThePanelFailsToShowIt) {
  Fixture fixture;
  fixture.Book("book", {LongChapter(), LongChapter()});
  fixture.Start();
  fixture.Settle();
  ASSERT_TRUE(fixture.Choose({"Text"}, true));
  ASSERT_EQ(fixture.viewer->Size(), 30);
  // The sans, which the viewer lays text out in as it draws the page again;
  // and, while the panel refreshes, Size marked and lowered.
  fixture.Press(Button::kRight);
  fixture.TickUntilRefreshing();
  ASSERT_TRUE(fixture.display.busy);
  fixture.Press(Button::kDown);
  fixture.Press(Button::kLeft);
  ASSERT_EQ(fixture.viewer->Size(), 30);
  // The refresh never ends, and the panel gives up, which closes the menu with
  // the size chosen in force.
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
  // Nothing chosen waits for a later moment: neither the menu nor sleep lays
  // text out again.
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
  // The panel does not start.
  fixture.display.failWrites = false;
  fixture.display.present = false;
  fixture.Go(Button::kDown);
  EXPECT_TRUE(fixture.Said("book: the panel did not start again: the next press tries again")) << fixture.AllLines();
  EXPECT_EQ(fixture.viewer->CurrentState(), State::kReady);
  EXPECT_FALSE(fixture.viewer->WorkWaiting());
  EXPECT_EQ(fixture.viewer->Shown(), 1U);
  // Nothing more happens until a press.
  fixture.Wait(BookViewer::kSaveAfterUs + 20'000);
  EXPECT_FALSE(fixture.Said("book: the panel started again")) << fixture.AllLines();
  // It starts at the next.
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
  // While the panel is down, the viewer saves the place of the page shown
  // when it is due.
  fixture.Wait(BookViewer::kSaveAfterUs + 20'000);
  EXPECT_EQ(fixture.LeftAt("book"), where);
  // Power, with no panel to put to sleep.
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
  // The import takes seconds, so the viewer shows its note, which the panel
  // fails to show.
  fixture.clock.step = 100'000;
  fixture.display.failWrites = true;
  fixture.Go(Button::kRight);
  const std::size_t failed = SaidAt(fixture, "book: the panel failed: the next press starts it again");
  const std::size_t noted = SaidAt(
      fixture, "book: chapter 2: importing it is taking a while: the viewer shows the note that it is being imported");
  EXPECT_LT(noted, failed) << fixture.AllLines();
  EXPECT_LT(failed, fixture.Lines().size()) << fixture.AllLines();
  // The import continued, and the chapter is imported.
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
