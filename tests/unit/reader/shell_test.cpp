#include "app/shell.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <optional>
#include <string>
#include <vector>

#include "books/card_paths.h"
#include "bundle_builder.h"
#include "core/byte_map.h"
#include "core/input.h"
#include "core/light.h"
#include "display_fakes.h"
#include "epub/memory_budget.h"
#include "library/library_screen.h"
#include "library/settings_screen.h"
#include "light_fakes.h"
#include "picture_books.h"
#include "reader/book_viewer.h"
#include "settings/reader_settings.h"
#include "settings/settings_file.h"
#include "test_books.h"
#include "ui/screen.h"
#include "viewer_fixture.h"

namespace {

using bn::core::Button;
using bn::core::InputEventKind;
using bn::reader::BookViewer;
using bn::reader::LibraryScreen;
using bn::reader::ReaderSettings;
using bn::reader::SettingsScreen;
using bn::reader::Shell;
using bn::reader::SleepScreen;
using bn::test::viewer::Fixture;
using bn::test::viewer::kMargin;
using bn::test::viewer::LongChapter;
using bn::test::viewer::Short;
using bn::ui::Screen;
using Op = bn::test::FakeDisplay::Op;

// Runs turns of the loop until `shell` has nothing more to do. Through each
// turn, the shell must answer the application as the book viewer, which has the
// panel, would.
void Settle(Fixture& fixture, Shell& shell) {
  const Screen& screen = shell;
  const BookViewer& book = shell.Book();
  int quiet = 0;
  for (int turn = 0; turn < 200000 && quiet <= 5; ++turn) {
    fixture.display.busy = false;
    shell.Tick();
    ASSERT_EQ(screen.Resting(), book.Resting());
    ASSERT_EQ(screen.WorkWaiting(), book.WorkWaiting());
    ASSERT_EQ(screen.Idle(), book.Idle());
    ASSERT_EQ(screen.SleepAfterUs(), book.SleepAfterUs());
    quiet = !fixture.display.busy && !shell.WorkWaiting() ? quiet + 1 : 0;
  }
  ASSERT_GT(quiet, 5) << "never settled";
}

void FinishWarning(Fixture& fixture) {
  for (int turn = 0; turn < 1000; ++turn) {
    fixture.display.busy = false;
    fixture.shell->Tick();
    if (fixture.shell->Idle() || fixture.shell->Resting()) {
      return;
    }
  }
  FAIL() << "card warning never settled";
}

TEST(Shell, BlockedCardShowsOneWarningWithoutListingOrRetrying) {
  Fixture fixture;
  fixture.Book("book", {LongChapter()});
  fixture.storage.blocked = true;
  fixture.Start();
  FinishWarning(fixture);
  ASSERT_TRUE(fixture.shell->Idle());
  ASSERT_NE(fixture.shell->Library(), nullptr);
  EXPECT_EQ(fixture.shell->Library()->Listings(), 0U);
  EXPECT_TRUE(fixture.Said("library: Memory card incompatible"));
  const auto refreshed = fixture.display.Count(Op::kRefresh);
  EXPECT_GT(refreshed, 0U);
  fixture.Press(Button::kConfirm);
  fixture.Press(Button::kBack);
  FinishWarning(fixture);
  ASSERT_NE(fixture.shell->Library(), nullptr);
  EXPECT_TRUE(fixture.shell->Library()->CardWarning());
  fixture.shell->Sleep();
  FinishWarning(fixture);
  EXPECT_TRUE(fixture.shell->Resting());
  EXPECT_EQ(fixture.display.Count(Op::kRefresh), refreshed);
  EXPECT_EQ(fixture.display.Count(Op::kSleep), 1U);
}

TEST(Shell, BlockedDuringImportReclaimsThePanelForTheWarning) {
  Fixture fixture;
  fixture.giveUpMemory = true;
  fixture.EpubBook("book", "/books/book.epub", 2, 12, {0});
  fixture.Start();
  fixture.Settle();
  fixture.Press(Button::kRight);
  for (int turn = 0; turn < 1000 && !fixture.viewer->Importing(); ++turn) {
    fixture.display.busy = false;
    fixture.shell->Tick();
  }
  ASSERT_TRUE(fixture.viewer->Importing());
  const auto refreshed = fixture.display.Count(Op::kRefresh);
  fixture.storage.blocked = true;
  EXPECT_TRUE(fixture.shell->WorkWaiting());
  FinishWarning(fixture);
  EXPECT_TRUE(fixture.shell->Idle());
  EXPECT_TRUE(fixture.Said("library: Memory card incompatible"));
  EXPECT_GT(fixture.display.Count(Op::kRefresh), refreshed);
  EXPECT_FALSE(fixture.viewer->SavingCount());
}

TEST(Shell, BlockedDuringListingKeepsTheWarningWhenSleepIsPending) {
  Fixture fixture;
  fixture.openFirst = false;
  fixture.Start();
  ASSERT_NE(fixture.shell->Library(), nullptr);
  fixture.shell->Sleep();
  fixture.storage.blocked = true;
  FinishWarning(fixture);
  EXPECT_TRUE(fixture.Said("library: Memory card incompatible"));
  EXPECT_TRUE(fixture.shell->Resting());
  EXPECT_GT(fixture.display.Count(Op::kRefresh), 0U);
  EXPECT_EQ(fixture.display.Count(Op::kSleep), 1U);
}

// Runs turns until the shell is ready for a touch, and checks that it is not
// while the panel still refreshes what it shows first.
void ExpectReadyForTouchOnlyOnceShown(Fixture& fixture) {
  Shell& shell = *fixture.shell;
  EXPECT_FALSE(shell.ReadyForTouch());
  int refreshes = 0;
  for (int turn = 0; turn < 200000 && !shell.ReadyForTouch(); ++turn) {
    if (fixture.display.busy) {
      ++refreshes;
      shell.Tick();
      ASSERT_FALSE(shell.ReadyForTouch()) << "the panel is still refreshing";
      fixture.display.busy = false;
    }
    shell.Tick();
  }
  EXPECT_TRUE(shell.ReadyForTouch());
  EXPECT_GT(refreshes, 0);
}

TEST(Shell, IsReadyForATouchOnceThePanelHasShownABooksPage) {
  Fixture fixture;
  fixture.Book("book", {LongChapter()});
  fixture.Start();
  ExpectReadyForTouchOnlyOnceShown(fixture);
  EXPECT_EQ(fixture.viewer->Shown(), 1U);
  fixture.Settle();
  fixture.Go(Button::kDown);
  EXPECT_TRUE(fixture.shell->ReadyForTouch());
}

// The note that a chapter is being prepared is on the panel first.
TEST(Shell, IsNotReadyForATouchWhileTheFirstChapterIsStillBeingPrepared) {
  Fixture fixture;
  fixture.EpubBook("book", "/books/book.epub", 2, 12, {});
  fixture.Start();
  for (int turn = 0; turn < 200000 && fixture.viewer->Shown() == 0; ++turn) {
    ASSERT_FALSE(fixture.shell->ReadyForTouch());
    fixture.display.busy = false;
    fixture.shell->Tick();
  }
  EXPECT_EQ(fixture.viewer->ChaptersImported(), 1U);
  EXPECT_TRUE(fixture.shell->ReadyForTouch());
}

TEST(Shell, IsReadyForATouchOnceThePanelHasShownTheLibrary) {
  Fixture fixture;
  fixture.openFirst = false;
  fixture.Book("book", {LongChapter()});
  fixture.Start();
  ASSERT_NE(fixture.shell->Library(), nullptr);
  ExpectReadyForTouchOnlyOnceShown(fixture);
  EXPECT_EQ(fixture.viewer->Shown(), 0U);
}

// A touch is what starts a failed panel again, and some devices have no key.
TEST(Shell, IsReadyForATouchWhenThePanelFailsBeforeItHasShownAnything) {
  for (const bool library : {false, true}) {
    Fixture fixture;
    fixture.openFirst = !library;
    fixture.Book("book", {LongChapter()});
    fixture.Start();
    EXPECT_FALSE(fixture.shell->ReadyForTouch());
    fixture.display.failWrites = true;  // The panel accepts no rows, and fails.
    for (int turn = 0; turn < 1000 && !fixture.shell->ReadyForTouch(); ++turn) {
      fixture.display.busy = false;
      fixture.shell->Tick();
    }
    EXPECT_TRUE(fixture.shell->ReadyForTouch()) << (library ? "library" : "book");
    EXPECT_EQ(fixture.viewer->Shown(), 0U);
  }
}

TEST(Shell, GivesTheBookViewerThePanelAndWhateverTheApplicationSendsTheScreen) {
  Fixture fixture;
  fixture.Book("book", {LongChapter()});
  bn::core::MemoryByteMap map(fixture.image);
  Shell shell(fixture.planes, fixture.clock, fixture.storage, fixture.stream, map, "en", kMargin,
              bn::epub::kBudgetWithoutPsram);
  EXPECT_EQ(shell.Book().Margin(), kMargin);
  EXPECT_EQ(shell.WantsLightSleep(), shell.Book().WantsLightSleep());
  EXPECT_EQ(shell.SleepAfterUs(), shell.Book().SleepAfterUs());

  shell.OpenFirstIfMissing();
  shell.Start();
  EXPECT_EQ(shell.Book().CurrentState(), BookViewer::State::kReady);
  Settle(fixture, shell);
  const std::size_t shown = shell.Book().Shown();
  EXPECT_GE(shown, 1u);

  shell.OnInput({.timeUs = fixture.clock.now, .button = Button::kDown, .kind = InputEventKind::kPress});
  shell.OnInput({.timeUs = fixture.clock.now, .button = Button::kDown, .kind = InputEventKind::kRelease});
  Settle(fixture, shell);
  EXPECT_EQ(shell.Book().Shown(), shown + 1);

  EXPECT_FALSE(shell.Resting());
  shell.Sleep();
  Settle(fixture, shell);
  EXPECT_TRUE(shell.Resting());
  EXPECT_EQ(fixture.display.Count(Op::kSleep), 1u);
}

TEST(Shell, BackFromBooksRestoresTheShownPageAndSavesItsPendingPlace) {
  Fixture fixture;
  fixture.drawAhead = true;
  fixture.Book("book", {LongChapter()});
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kDown);
  const auto shown = fixture.Where();
  fixture.Go(Button::kConfirm);
  fixture.Go(Button::kUp);
  fixture.Go(Button::kConfirm);
  ASSERT_NE(fixture.shell->Library(), nullptr);
  EXPECT_EQ(fixture.shell->SleepAfterUs(), BookViewer::kSleepAfterUs);
  EXPECT_EQ(fixture.LeftAt("book"), shown);
  fixture.Go(Button::kBack);
  EXPECT_EQ(fixture.shell->Library(), nullptr);
  EXPECT_FALSE(fixture.viewer->MenuOpen());
  EXPECT_EQ(fixture.Where(), shown);
  fixture.Go(Button::kDown);
  EXPECT_NE(fixture.Where(), shown);
}

TEST(Shell, TheLibraryShowsHowMuchOfTheOpenBookThePageShownReaches) {
  Fixture fixture;
  fixture.pageChrome = true;
  fixture.drawAhead = true;  // So that the viewer has also worked out the next page's share.
  fixture.Book("book", {Short(1), Short(1), Short(1), Short(1)});
  fixture.Start();
  fixture.Settle();
  std::vector<std::string> shares;
  for (int visit = 0; visit < 2; ++visit) {
    fixture.Go(Button::kDown);
    const auto share = fixture.viewer->ShownShare();
    if (!share) {
      FAIL() << "the viewer worked out no percentage";
    }
    fixture.Go(Button::kConfirm);
    fixture.Go(Button::kUp);
    fixture.Go(Button::kConfirm);
    ASSERT_NE(fixture.shell->Library(), nullptr);
    shares.push_back(fixture.shell->Library()->List().Source().MenuTextAt(0, 0).value);
    EXPECT_EQ(shares.back(), (share->exact ? "" : "~") + std::to_string(share->percent) + "%");
    EXPECT_TRUE(fixture.Said("library: the open book's row is saved"));
    fixture.Go(Button::kBack);
  }
  EXPECT_NE(shares.front(), shares.back());
}

TEST(Shell, TheLibraryOpensNoBookAgainWhoseEpubIsStillTheOneThatWasRead) {
  Fixture fixture;
  fixture.pageChrome = true;
  fixture.Book("a", {Short(1), Short(1), Short(1), Short(1)});
  fixture.Book("b", {Short(1), Short(1)});
  fixture.Start();
  fixture.Settle();
  // The first book, then the second, each left for the library.
  for (const bool second : {false, true}) {
    if (second) {
      fixture.Go(Button::kDown);
      fixture.Go(Button::kConfirm);
      ASSERT_EQ(fixture.shell->Library(), nullptr);
      ASSERT_EQ(fixture.BookPlace(), 1U);
    }
    fixture.Go(Button::kDown);
    fixture.storage.reads.clear();
    ASSERT_TRUE(fixture.Choose({"Books"}, true));
    ASSERT_NE(fixture.shell->Library(), nullptr);
  }
  const auto row = [&fixture](std::size_t at) { return fixture.shell->Library()->List().Source().MenuTextAt(0, at); };
  EXPECT_NE(row(0).value, "New");
  EXPECT_NE(row(0).value, "");
  EXPECT_NE(row(1).value, "New");
  EXPECT_FALSE(
      std::ranges::any_of(fixture.storage.reads, [](const auto& read) { return read.path.starts_with("/books/"); }));
}

TEST(Shell, TheLibraryShowsTheOpenBooksCoverAndGivesTheViewerItsPicturesBack) {
  // With and without the memory that the viewer shares with an import.
  for (const bool shares : {false, true}) {
    SCOPED_TRACE(shares);
    Fixture fixture;
    fixture.giveUpMemory = shares;
    const std::vector<bn::test::PictureFile> files = {
        {.name = "OEBPS/a.png", .bytes = bn::test::viewer::LevelsPng(40, 30)},
        {.name = "OEBPS/cover.png", .bytes = bn::test::viewer::LevelsPng(200, 300), .cover = true}};
    const std::vector<bn::test::BookChapter> chapters(
        3, {.imported = true, .blocks = {bn::test::BookPictureBlock(0, 40, 30)}});
    ASSERT_TRUE(
        bn::test::PutPictureBook(fixture.storage, "/books/book.epub", Fixture::BundleOf("book"), files, chapters));
    fixture.Start();
    fixture.Settle();
    for (int visit = 0; visit < 4; ++visit) {
      SCOPED_TRACE(visit);
      ASSERT_TRUE(fixture.Choose({"Books"}, true));
      fixture.Wait(LibraryScreen::kCoverPauseUs);
      const auto* library = fixture.shell->Library();
      ASSERT_NE(library, nullptr);
      const auto picture = library->List().Source().MenuTextAt(0, 0).picture;
      if (!picture || picture->size.Empty()) {
        FAIL() << "the row shows the cover" << fixture.AllLines();
      }
      fixture.Go(Button::kBack);
      ASSERT_EQ(fixture.shell->Library(), nullptr);
      fixture.Go(visit % 2 == 0 ? Button::kRight : Button::kLeft);
      EXPECT_GE(bn::test::viewer::PictureTop(fixture, kMargin, 40, 30), 0) << fixture.AllLines();
    }
    EXPECT_EQ(fixture.LinesThatBegin("library: made 1 cover and found 0 in").size(), 1U);
    EXPECT_EQ(fixture.LinesThatBegin("library: made 0 covers and found 1 in").size(), 3U);
  }
}

TEST(Shell, TheLibraryShowsTheCoversOfOtherBooksAndGivesTheViewerItsPicturesBack) {
  for (const bool shares : {false, true}) {
    SCOPED_TRACE(shares);
    Fixture fixture;
    fixture.giveUpMemory = shares;
    const std::vector<bn::test::BookChapter> chapters(
        3, {.imported = true, .blocks = {bn::test::BookPictureBlock(0, 40, 30)}});
    for (const std::string name : {"a", "b"}) {
      const std::vector<bn::test::PictureFile> files = {
          {.name = "OEBPS/a.png", .bytes = bn::test::viewer::LevelsPng(40, 30)},
          {.name = "OEBPS/cover.png", .bytes = bn::test::viewer::LevelsPng(200, 300), .cover = true}};
      ASSERT_TRUE(bn::test::PutPictureBook(fixture.storage, "/books/" + name + ".epub", Fixture::BundleOf(name), files,
                                           chapters));
    }
    fixture.Start();
    fixture.Settle();
    // The library records the first book as the reader leaves it for the second.
    ASSERT_TRUE(fixture.Choose({"Books", "b"}));
    for (int visit = 0; visit < 3; ++visit) {
      SCOPED_TRACE(visit);
      ASSERT_TRUE(fixture.Choose({"Books"}, true));
      fixture.Wait(LibraryScreen::kCoverPauseUs);
      const auto* library = fixture.shell->Library();
      ASSERT_NE(library, nullptr);
      EXPECT_TRUE(library->Books().NameAt(0).starts_with('b'));
      for (std::size_t row = 0; row < 2; ++row) {
        const auto picture = library->List().Source().MenuTextAt(0, row).picture;
        EXPECT_TRUE(picture && !picture->size.Empty()) << row << fixture.AllLines();
      }
      fixture.Go(Button::kBack);
      ASSERT_EQ(fixture.shell->Library(), nullptr);
      // A page of the open book that has a picture of its own.
      fixture.Go(visit % 2 == 0 ? Button::kRight : Button::kLeft);
      EXPECT_GE(bn::test::viewer::PictureTop(fixture, kMargin, 40, 30), 0) << fixture.AllLines();
    }
    EXPECT_FALSE(fixture.LinesThatBegin("library: made 0 covers and found 2 in").empty()) << fixture.AllLines();
  }
}

TEST(Shell, TheLibraryReadsTitlesAndMakesTheCoverInTheSameMemory) {
  Fixture fixture;
  fixture.giveUpMemory = true;
  const std::vector<bn::test::PictureFile> files = {
      {.name = "OEBPS/cover.png", .bytes = bn::test::viewer::LevelsPng(200, 300), .cover = true}};
  const std::vector<bn::test::BookChapter> chapters = {Short(1)};
  ASSERT_TRUE(bn::test::PutPictureBook(fixture.storage, "/books/a.epub", Fixture::BundleOf("a"), files, chapters));
  // One new book on the first page, which has a cover too, and another after it.
  fixture.storage.Put("/books/b.epub", bn::test::PackagedEpub("The Second", "Its Author", files));
  fixture.storage.Put("/books/c.epub", bn::test::EpubNamed("The Third", "Its Author"));
  fixture.Start();
  fixture.Settle();
  ASSERT_TRUE(fixture.Choose({"Books"}, true));
  ASSERT_NE(fixture.shell->Library(), nullptr);
  const auto check = [&fixture](const std::string& title) {
    fixture.Wait(LibraryScreen::kCoverPauseUs);
    const auto row = [&fixture](std::size_t at) { return fixture.shell->Library()->List().Source().MenuTextAt(0, at); };
    EXPECT_EQ(fixture.LinesThatBegin("library: made 2 covers and found 0 in").size(), 1U) << fixture.AllLines();
    for (std::size_t at = 0; at < 2; ++at) {
      const auto picture = row(at).picture;
      EXPECT_TRUE(picture && !picture->size.Empty()) << at;
    }
    EXPECT_EQ(row(1).label, title) << fixture.AllLines();
    EXPECT_EQ(fixture.AllLines().find("no memory"), std::string::npos) << fixture.AllLines();
  };
  check("The Second");

  // The library knows the cover's size now, but the cache has lost the cover, and
  // another file has taken the second book's place.
  fixture.Stop();
  std::erase_if(fixture.storage.entries,
                [](const auto& entry) { return entry.first.starts_with(bn::reader::kPicturesFolder); });
  fixture.storage.Put("/books/b.epub", bn::test::PackagedEpub("Another Second", "Its Author", files));
  fixture.StartAgain();
  ASSERT_TRUE(fixture.Choose({"Books"}, true));
  ASSERT_NE(fixture.shell->Library(), nullptr);
  check("Another Second");
}

TEST(Shell, TheLibraryShowsTheOpenBooksProgressAfterTheCardRejectedAWrite) {
  // The card rejects the write of the place as the reader leaves the book. The
  // row's title and author come from the bundle, whose file is open then.
  Fixture fixture;
  fixture.pageChrome = true;
  fixture.Book("book", {Short(1), Short(1), Short(1), Short(1)});
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kDown);
  const auto share = fixture.viewer->ShownShare();
  if (!share) {
    FAIL() << "the viewer worked out no percentage";
  }
  fixture.Go(Button::kConfirm);
  fixture.Go(Button::kUp);
  fixture.storage.failWriteAfter = 0;
  fixture.Go(Button::kConfirm);
  ASSERT_NE(fixture.shell->Library(), nullptr);
  ASSERT_TRUE(fixture.Said("the shelf could not save its place")) << fixture.AllLines();
  EXPECT_EQ(fixture.shell->Library()->List().Source().MenuTextAt(0, 0).value,
            (share->exact ? "" : "~") + std::to_string(share->percent) + "%");
  EXPECT_TRUE(fixture.Said("library: the open book's row is saved")) << fixture.AllLines();
}

TEST(Shell, QueuedChoiceGoesToTheLibraryAndSleepWaitsForItsRefresh) {
  Fixture fixture;
  fixture.Book("a", {LongChapter()});
  fixture.Book("b", {LongChapter()});
  fixture.Start();
  fixture.Settle();
  fixture.Press(Button::kConfirm);
  fixture.Press(Button::kUp);
  fixture.Press(Button::kConfirm);
  fixture.Press(Button::kDown);
  fixture.Press(Button::kConfirm);
  fixture.Settle();
  EXPECT_EQ(fixture.BookPlace(), 1U);
  ASSERT_TRUE(fixture.Choose({"Books"}, true));
  ASSERT_NE(fixture.shell->Library(), nullptr);
  fixture.Press(Button::kUp);
  fixture.TickUntilRefreshing();
  fixture.shell->Sleep();
  EXPECT_FALSE(fixture.shell->Resting());
  fixture.Settle();
  EXPECT_TRUE(fixture.shell->Resting());
  EXPECT_EQ(fixture.display.Count(Op::kSleep), 1U);
}

TEST(Shell, StartsInTheLibraryThenResumesTheFirstBookEvenAtIndexZero) {
  Fixture fixture;
  fixture.openFirst = false;
  fixture.Book("a", {LongChapter()});
  fixture.Book("b", {LongChapter()});
  fixture.Start();
  fixture.Settle();
  ASSERT_NE(fixture.shell->Library(), nullptr);
  EXPECT_FALSE(fixture.viewer->HasPage());
  fixture.Go(Button::kBack);
  ASSERT_NE(fixture.shell->Library(), nullptr);
  fixture.Go(Button::kConfirm);
  ASSERT_EQ(fixture.shell->Library(), nullptr);
  ASSERT_TRUE(fixture.viewer->HasPage());
  fixture.Go(Button::kDown);
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  const auto place = fixture.Where();
  fixture.StartAgain();
  EXPECT_EQ(fixture.shell->Library(), nullptr);
  EXPECT_EQ(fixture.BookPlace(), 0U);
  EXPECT_EQ(fixture.Where(), place);
}

TEST(Shell, OpensTheSavedBookAndPutsItFirstInTheLibrary) {
  Fixture fixture;
  fixture.openFirst = false;
  // A hundred books, the last of which is the one read.
  for (int book = 100; book < 199; ++book) {
    fixture.storage.Put(Fixture::EpubOf("book " + std::to_string(book)), {1});
  }
  fixture.Book("book 199", {LongChapter()});
  fixture.Start();
  fixture.Settle();
  ASSERT_NE(fixture.shell->Library(), nullptr);
  // Past the tabs, to the last book.
  fixture.Go(Button::kUp);
  fixture.Go(Button::kUp);
  fixture.Go(Button::kConfirm);
  ASSERT_TRUE(fixture.viewer->HasPage()) << fixture.AllLines();
  EXPECT_EQ(fixture.viewer->BookName(), "book 199.epub");
  fixture.Go(Button::kDown);
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  const auto place = fixture.Where();

  fixture.StartAgain();
  EXPECT_EQ(fixture.shell->Library(), nullptr);
  EXPECT_EQ(fixture.viewer->BookName(), "book 199.epub");
  EXPECT_EQ(fixture.Where(), place);
  ASSERT_TRUE(fixture.Choose({"Books"}, true));
  ASSERT_NE(fixture.shell->Library(), nullptr);
  EXPECT_EQ(fixture.shell->Library()->List().Mark(), 0U);
  EXPECT_EQ(fixture.shell->Library()->Books().NameAt(0), "book 199.epub");
}

// Remove a card with a saved book when the library needs a new window.
void LoseCardInLibrary(Fixture& fixture) {
  fixture.openFirst = false;
  fixture.Book("a", {LongChapter()});
  for (int book = 0; book < 100; ++book) {
    fixture.storage.Put(Fixture::EpubOf("z" + std::to_string(book)), {1});
  }
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kConfirm);
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  ASSERT_TRUE(fixture.Choose({"Books"}, true));
  ASSERT_NE(fixture.shell->Library(), nullptr);
  fixture.storage.TakeOut();
  for (int turn = 0; turn < 25 && fixture.shell->Library()->List().Source().MenuCount(0) != 0; ++turn) {
    fixture.Go(Button::kRight);
  }
  ASSERT_EQ(fixture.shell->Library()->List().Source().MenuCount(0), 0U);
}

TEST(Shell, RetryAfterAListingFailsReadsTheReplacementCardsSettings) {
  Fixture replacement;
  replacement.Book("a", {LongChapter()});
  replacement.Book("b", {LongChapter()});
  replacement.Start();
  replacement.Settle();
  ASSERT_TRUE(replacement.Choose({"Books", "b"}));
  ASSERT_TRUE(replacement.ChooseText("Size", "Small"));
  replacement.Wait(BookViewer::kSaveAfterUs + 1000);
  replacement.Stop();

  Fixture fixture;
  ASSERT_NO_FATAL_FAILURE(LoseCardInLibrary(fixture));
  fixture.storage.entries.swap(replacement.storage.entries);
  fixture.storage.PutBack();
  fixture.Go(Button::kConfirm);
  ASSERT_EQ(fixture.shell->Library(), nullptr);
  EXPECT_TRUE(fixture.viewer->HasPage());
  EXPECT_EQ(fixture.viewer->BookName(), "b.epub");
  EXPECT_EQ(fixture.viewer->Size(), 20);
}

TEST(Shell, RetryOnAFreshCardCannotReturnToThePreviousCardsBook) {
  Fixture replacement;
  replacement.Book("a", {LongChapter()});
  Fixture fixture;
  ASSERT_NO_FATAL_FAILURE(LoseCardInLibrary(fixture));
  fixture.storage.entries.swap(replacement.storage.entries);
  fixture.storage.PutBack();
  fixture.Go(Button::kConfirm);
  ASSERT_NE(fixture.shell->Library(), nullptr);
  EXPECT_TRUE(fixture.viewer->BookName().empty());
  EXPECT_FALSE(fixture.viewer->HasPage());
  fixture.Go(Button::kBack);
  ASSERT_NE(fixture.shell->Library(), nullptr);
  fixture.Go(Button::kConfirm);
  EXPECT_TRUE(fixture.viewer->HasPage());
}

TEST(Shell, AListingFailureStopsTheTourWithoutReportingSuccess) {
  for (const bool first : {true, false}) {
    Fixture fixture;
    fixture.tour = true;
    fixture.Book("a", {LongChapter()});
    fixture.Book("b", {LongChapter()});
    if (first) {
      fixture.storage.failListingAfter = 0;
    }
    fixture.Start();
    fixture.storage.failListingAfter = 0;
    fixture.Settle();
    EXPECT_TRUE(fixture.viewer->TourDone());
    EXPECT_FALSE(fixture.Said("book: the tour is done."));
    EXPECT_TRUE(fixture.Said("book: the tour stopped: cannot list the books (failed)"));
  }
}

TEST(Shell, ShowsTheBooksFoundOnRetryAndWaitsForAnExplicitChoice) {
  Fixture fixture;
  fixture.openFirst = false;
  fixture.Start();
  fixture.Settle();
  ASSERT_NE(fixture.shell->Library(), nullptr);
  fixture.Book("a", {LongChapter()});
  fixture.Book("b", {LongChapter()});
  fixture.Go(Button::kConfirm);
  ASSERT_NE(fixture.shell->Library(), nullptr);
  EXPECT_FALSE(fixture.viewer->HasPage());
  fixture.Go(Button::kDown);
  fixture.Go(Button::kConfirm);
  EXPECT_EQ(fixture.BookPlace(), 1U);
  EXPECT_TRUE(fixture.viewer->HasPage());
}

// The settings that the card has.
ReaderSettings SettingsOnCard(Fixture& fixture) {
  bn::reader::SettingsFile file(fixture.storage);
  const auto read = file.Read(bn::reader::kSettingsPath);
  if (!read) {
    ADD_FAILURE() << "the card has no settings";
    return {};
  }
  return *read;
}

TEST(Shell, GoesFromABookToTheLibraryItsSettingsAndBackToThePage) {
  Fixture fixture;
  fixture.Book("book", {LongChapter()});
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kDown);
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  const auto place = fixture.Where();
  const auto page = fixture.display.shownLevels;
  ASSERT_TRUE(fixture.Choose({"Books"}, true));
  ASSERT_NE(fixture.shell->Library(), nullptr);
  EXPECT_EQ(fixture.shell->Settings(), nullptr);
  const std::size_t rows = fixture.LinesThatBegin("library: the open book's row is saved").size();

  fixture.Go(Button::kRight);
  EXPECT_EQ(fixture.shell->Library(), nullptr);
  const SettingsScreen* settings = fixture.shell->Settings();
  ASSERT_NE(settings, nullptr);
  EXPECT_TRUE(fixture.shell->Idle());
  EXPECT_FALSE(fixture.shell->Resting());
  EXPECT_FALSE(fixture.shell->WorkWaiting());
  EXPECT_FALSE(settings->Touched());
  EXPECT_EQ(fixture.shell->SleepAfterUs(), fixture.viewer->SleepAfterUs());
  // A choice there is the book's too, and the card has it at once.
  fixture.Go(Button::kConfirm);
  fixture.Go(Button::kDown);
  fixture.Go(Button::kConfirm);
  EXPECT_EQ(SettingsOnCard(fixture).sleepScreen, SleepScreen::kBand);
  EXPECT_EQ(SettingsOnCard(fixture).Book(), "/books/book.epub");

  fixture.Go(Button::kBack);
  EXPECT_EQ(fixture.shell->Settings(), nullptr);
  ASSERT_NE(fixture.shell->Library(), nullptr);
  EXPECT_EQ(fixture.shell->Library()->List().Mark(), 0U);
  EXPECT_EQ(fixture.LinesThatBegin("library: the open book's row is saved").size(), rows)
      << "nothing about the book has changed";
  fixture.Go(Button::kBack);
  EXPECT_EQ(fixture.shell->Library(), nullptr);
  EXPECT_EQ(fixture.Where(), place);
  EXPECT_EQ(fixture.display.shownLevels, page);
  // It sleeps as chosen.
  fixture.shell->Sleep();
  fixture.Settle();
  EXPECT_NE(fixture.display.shownLevels, page);
  EXPECT_TRUE(fixture.Said("a band over the page")) << fixture.AllLines();
}

TEST(Shell, NamesTheDeviceInTheSettingsAsInTheBooksMenu) {
  Fixture fixture;
  fixture.Book("book", {LongChapter()});
  fixture.Start();
  fixture.viewer->NameDevice("Xteink X4", "00:00:5E:00:53:01");
  fixture.Settle();
  ASSERT_TRUE(fixture.Choose({"Books"}, true));
  fixture.Go(Button::kRight);
  ASSERT_NE(fixture.shell->Settings(), nullptr);
  // Down past Sleep screen, the only setting of this device.
  fixture.Go(Button::kDown);
  fixture.Go(Button::kConfirm);
  const bn::ui::ControlMenu& menu = fixture.shell->Settings()->Menu();
  ASSERT_EQ(menu.Title(), "About");
  ASSERT_GT(menu.Count(), 5U);
  EXPECT_EQ(menu.TextAt(2).second, "Xteink X4");
  EXPECT_EQ(menu.TextAt(3).second, "00:00:5E:00:53:01");
  EXPECT_EQ(menu.TextAt(4).label, "Fonts");
}

TEST(Shell, HandsPressesFromTheLibraryToTheSettingsAndBack) {
  Fixture fixture;
  fixture.Book("book", {LongChapter()});
  fixture.Start();
  fixture.Settle();
  ASSERT_TRUE(fixture.Choose({"Books"}, true));
  // Right, to the settings; Confirm, into the sleep screens; Down, to the second.
  fixture.Press(Button::kRight);
  fixture.Press(Button::kConfirm);
  fixture.Press(Button::kDown);
  fixture.Settle();
  ASSERT_NE(fixture.shell->Settings(), nullptr);
  EXPECT_EQ(fixture.shell->Settings()->Menu().Title(), "Sleep screen");
  EXPECT_EQ(fixture.shell->Settings()->Menu().Mark(), 1U);
  // Back twice, to the library, and once more, to the book.
  fixture.Press(Button::kBack);
  fixture.Press(Button::kBack);
  fixture.Press(Button::kBack);
  fixture.Settle();
  EXPECT_EQ(fixture.shell->Settings(), nullptr);
  EXPECT_EQ(fixture.shell->Library(), nullptr);
  EXPECT_TRUE(fixture.viewer->HasPage());
}

TEST(Shell, RemembersThatTheReaderTouchedTheScreenFromTabToTab) {
  Fixture fixture;
  fixture.Book("book", {LongChapter()});
  fixture.Start();
  fixture.Settle();
  ASSERT_TRUE(fixture.Choose({"Books"}, true));
  fixture.TouchAt(fixture.viewer->PageWidth() / 2, 1);
  fixture.Settle();
  ASSERT_NE(fixture.shell->Settings(), nullptr);
  EXPECT_TRUE(fixture.shell->Settings()->Touched());
  EXPECT_FALSE(fixture.shell->Settings()->Menu().Lists().Frame().mark);
  fixture.TouchAt(fixture.viewer->PageWidth() / 4, 1);
  fixture.Settle();
  ASSERT_NE(fixture.shell->Library(), nullptr);
  EXPECT_TRUE(fixture.shell->Library()->Touched());
  EXPECT_TRUE(fixture.shell->Library()->Spots().back);
}

TEST(Shell, KeepsWhatTheReaderSetsBeforeAnyBookIsOpen) {
  Fixture fixture;
  fixture.openFirst = false;
  fixture.Book("book", {LongChapter()});
  fixture.Start();
  fixture.Settle();
  ASSERT_NE(fixture.shell->Library(), nullptr);
  fixture.Go(Button::kRight);
  ASSERT_NE(fixture.shell->Settings(), nullptr);
  fixture.Go(Button::kConfirm);
  fixture.Go(Button::kDown);
  fixture.Go(Button::kConfirm);
  fixture.shell->Sleep();
  fixture.Settle();
  EXPECT_TRUE(fixture.shell->Resting());

  fixture.StartAgain();
  ASSERT_NE(fixture.shell->Library(), nullptr) << "the settings name no book";
  EXPECT_EQ(fixture.shell->Device().SleepScreenChosen(), SleepScreen::kBand);
  fixture.Go(Button::kConfirm);
  ASSERT_TRUE(fixture.viewer->HasPage());
  EXPECT_EQ(fixture.viewer->Size(), 30) << "text starts at the size it always does";
}

TEST(Shell, SavesASwitchOfTheLightWhenItSleepsInTheSettings) {
  Fixture fixture;
  bn::test::FakeLight light;
  light.level = bn::core::LightAt(40);
  fixture.light = &light;
  fixture.Book("book", {LongChapter()});
  fixture.Start();
  fixture.Settle();
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  ASSERT_TRUE(fixture.Choose({"Books"}, true));
  fixture.Go(Button::kRight);
  ASSERT_NE(fixture.shell->Settings(), nullptr);
  Screen& screen = *fixture.shell;
  screen.LightSwitched(light.Toggle());
  fixture.Settle();
  EXPECT_EQ(SettingsOnCard(fixture).lightOn, std::nullopt);
  screen.Sleep();
  EXPECT_FALSE(screen.Resting());
  EXPECT_TRUE(screen.WorkWaiting());
  fixture.Settle();
  EXPECT_TRUE(screen.Resting());
  EXPECT_EQ(SettingsOnCard(fixture).lightOn, false);
  EXPECT_EQ(fixture.display.Count(Op::kSleep), 1U);
}

TEST(Shell, BlockedInTheSettingsShowsTheWarningAlsoWhenSleepIsPending) {
  for (const bool sleeping : {false, true}) {
    Fixture fixture;
    fixture.Book("book", {LongChapter()});
    fixture.Start();
    fixture.Settle();
    ASSERT_TRUE(fixture.Choose({"Books"}, true));
    fixture.Go(Button::kRight);
    ASSERT_NE(fixture.shell->Settings(), nullptr);
    if (sleeping) {
      fixture.shell->Sleep();
    }
    fixture.storage.blocked = true;
    FinishWarning(fixture);
    EXPECT_EQ(fixture.shell->Settings(), nullptr);
    ASSERT_NE(fixture.shell->Library(), nullptr);
    EXPECT_TRUE(fixture.shell->Library()->CardWarning());
    EXPECT_TRUE(fixture.Said("library: Memory card incompatible"));
    EXPECT_EQ(fixture.shell->Resting(), sleeping);
  }
}

TEST(Shell, ATouchThatChoosesTheFirstBookAlsoEnablesBackInTheMenu) {
  Fixture fixture;
  fixture.openFirst = false;
  fixture.Book("book", {LongChapter()});
  fixture.Start();
  fixture.Settle();
  ASSERT_NE(fixture.shell->Library(), nullptr);
  fixture.TouchItem(0);
  fixture.Settle();
  ASSERT_TRUE(fixture.viewer->HasPage());
  fixture.Go(Button::kConfirm);
  EXPECT_TRUE(fixture.viewer->ShownMenuSpots().parts.Has(bn::ui::PartSpots::Part::kBack));
}

}  // namespace
