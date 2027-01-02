#include "app/screen_switcher.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "books/card_paths.h"
#include "bundle_builder.h"
#include "core/byte_map.h"
#include "core/input.h"
#include "core/light.h"
#include "core/power.h"
#include "display_fakes.h"
#include "epub/memory_budget.h"
#include "library/library_screen.h"
#include "library/library_tabs.h"
#include "library/settings_screen.h"
#include "light_fakes.h"
#include "picture_books.h"
#include "reader/book_viewer.h"
#include "settings/reader_settings.h"
#include "settings/settings_file.h"
#include "test_books.h"
#include "ui/menu.h"
#include "ui/part_spots.h"
#include "ui/screen.h"
#include "viewer_fixture.h"

namespace {

using bn::core::Button;
using bn::core::InputEventKind;
using bn::reader::BookViewer;
using bn::reader::LibraryScreen;
using bn::reader::LibraryTab;
using bn::reader::ReaderSettings;
using bn::reader::ScreenSwitcher;
using bn::reader::SettingsScreen;
using bn::reader::SleepScreen;
using bn::test::viewer::Fixture;
using bn::test::viewer::kMargin;
using bn::test::viewer::LongChapter;
using bn::test::viewer::Short;
using bn::ui::Screen;
using Op = bn::test::FakeDisplay::Op;

// Runs turns of the loop until `switcher` has nothing more to do. In each turn,
// checks that `switcher` gives the application the same answers as the book
// viewer, which has the panel.
void Settle(Fixture& fixture, ScreenSwitcher& switcher) {
  const Screen& screen = switcher;
  const BookViewer& book = switcher.Book();
  int quiet = 0;
  for (int turn = 0; turn < 200000 && quiet <= 5; ++turn) {
    fixture.display.busy = false;
    switcher.Tick();
    ASSERT_EQ(screen.Resting(), book.Resting());
    ASSERT_EQ(screen.WorkWaiting(), book.WorkWaiting());
    ASSERT_EQ(screen.Idle(), book.Idle());
    ASSERT_EQ(screen.SleepAfterUs(), book.SleepAfterUs());
    quiet = !fixture.display.busy && !switcher.WorkWaiting() ? quiet + 1 : 0;
  }
  ASSERT_GT(quiet, 5) << "never settled";
}

void FinishWarning(Fixture& fixture) {
  for (int turn = 0; turn < 1000; ++turn) {
    fixture.display.busy = false;
    fixture.switcher->Tick();
    if (fixture.switcher->Idle() || fixture.switcher->Resting()) {
      return;
    }
  }
  FAIL() << "card warning never settled";
}

TEST(ScreenSwitcher, BlockedCardShowsOneWarningWithoutListingOrRetrying) {
  Fixture fixture;
  fixture.Book("book", {LongChapter()});
  fixture.storage.blocked = true;
  fixture.Start();
  FinishWarning(fixture);
  ASSERT_TRUE(fixture.switcher->Idle());
  ASSERT_NE(fixture.switcher->Library(), nullptr);
  EXPECT_EQ(fixture.switcher->Library()->Listings(), 0U);
  EXPECT_TRUE(fixture.Said("library: Memory card incompatible"));
  const auto refreshed = fixture.display.Count(Op::kRefresh);
  EXPECT_GT(refreshed, 0U);
  fixture.Press(Button::kConfirm);
  fixture.Press(Button::kBack);
  FinishWarning(fixture);
  ASSERT_NE(fixture.switcher->Library(), nullptr);
  EXPECT_TRUE(fixture.switcher->Library()->CardWarning());
  fixture.switcher->Sleep();
  FinishWarning(fixture);
  EXPECT_TRUE(fixture.switcher->Resting());
  EXPECT_EQ(fixture.display.Count(Op::kRefresh), refreshed);
  EXPECT_EQ(fixture.display.Count(Op::kSleep), 1U);
}

TEST(ScreenSwitcher, BlockedDuringImportReclaimsThePanelForTheWarning) {
  Fixture fixture;
  fixture.giveUpMemory = true;
  fixture.EpubBook("book", "/books/book.epub", 2, 12, {0});
  fixture.Start();
  fixture.Settle();
  fixture.Press(Button::kRight);
  for (int turn = 0; turn < 1000 && !fixture.viewer->Importing(); ++turn) {
    fixture.display.busy = false;
    fixture.switcher->Tick();
  }
  ASSERT_TRUE(fixture.viewer->Importing());
  const auto refreshed = fixture.display.Count(Op::kRefresh);
  fixture.storage.blocked = true;
  EXPECT_TRUE(fixture.switcher->WorkWaiting());
  FinishWarning(fixture);
  EXPECT_TRUE(fixture.switcher->Idle());
  EXPECT_TRUE(fixture.Said("library: Memory card incompatible"));
  EXPECT_GT(fixture.display.Count(Op::kRefresh), refreshed);
  EXPECT_FALSE(fixture.viewer->SavingCount());
}

TEST(ScreenSwitcher, BlockedDuringListingKeepsTheWarningWhenSleepIsPending) {
  Fixture fixture;
  fixture.openFirst = false;
  fixture.Start();
  ASSERT_NE(fixture.switcher->Library(), nullptr);
  fixture.switcher->Sleep();
  fixture.storage.blocked = true;
  FinishWarning(fixture);
  EXPECT_TRUE(fixture.Said("library: Memory card incompatible"));
  EXPECT_TRUE(fixture.switcher->Resting());
  EXPECT_GT(fixture.display.Count(Op::kRefresh), 0U);
  EXPECT_EQ(fixture.display.Count(Op::kSleep), 1U);
}

// Runs turns until the switcher is ready for a touch, and checks that it is not
// ready during the panel's first refresh.
void ExpectReadyForTouchOnlyOnceShown(Fixture& fixture) {
  ScreenSwitcher& switcher = *fixture.switcher;
  EXPECT_FALSE(switcher.ReadyForTouch());
  int refreshes = 0;
  for (int turn = 0; turn < 200000 && !switcher.ReadyForTouch(); ++turn) {
    if (fixture.display.busy) {
      ++refreshes;
      switcher.Tick();
      ASSERT_FALSE(switcher.ReadyForTouch()) << "the panel is still refreshing";
      fixture.display.busy = false;
    }
    switcher.Tick();
  }
  EXPECT_TRUE(switcher.ReadyForTouch());
  EXPECT_GT(refreshes, 0);
}

TEST(ScreenSwitcher, IsReadyForATouchOnceThePanelHasShownABooksPage) {
  Fixture fixture;
  fixture.Book("book", {LongChapter()});
  fixture.Start();
  ExpectReadyForTouchOnlyOnceShown(fixture);
  EXPECT_EQ(fixture.viewer->Shown(), 1U);
  fixture.Settle();
  fixture.Go(Button::kDown);
  EXPECT_TRUE(fixture.switcher->ReadyForTouch());
}

// The panel first shows the note that the chapter is being prepared.
TEST(ScreenSwitcher, IsNotReadyForATouchWhileTheFirstChapterIsStillBeingPrepared) {
  Fixture fixture;
  fixture.EpubBook("book", "/books/book.epub", 2, 12, {});
  fixture.Start();
  for (int turn = 0; turn < 200000 && fixture.viewer->Shown() == 0; ++turn) {
    ASSERT_FALSE(fixture.switcher->ReadyForTouch());
    fixture.display.busy = false;
    fixture.switcher->Tick();
  }
  EXPECT_EQ(fixture.viewer->ChaptersImported(), 1U);
  EXPECT_TRUE(fixture.switcher->ReadyForTouch());
}

TEST(ScreenSwitcher, IsReadyForATouchOnceThePanelHasShownTheLibrary) {
  Fixture fixture;
  fixture.openFirst = false;
  fixture.Book("book", {LongChapter()});
  fixture.Start();
  ASSERT_NE(fixture.switcher->Library(), nullptr);
  ExpectReadyForTouchOnlyOnceShown(fixture);
  EXPECT_EQ(fixture.viewer->Shown(), 0U);
}

// On a device without buttons, only a touch can start a failed panel again.
TEST(ScreenSwitcher, IsReadyForATouchWhenThePanelFailsBeforeItHasShownAnything) {
  for (const bool library : {false, true}) {
    Fixture fixture;
    fixture.openFirst = !library;
    fixture.Book("book", {LongChapter()});
    fixture.Start();
    EXPECT_FALSE(fixture.switcher->ReadyForTouch());
    fixture.display.failWrites = true;  // The panel accepts no rows, and fails.
    for (int turn = 0; turn < 1000 && !fixture.switcher->ReadyForTouch(); ++turn) {
      fixture.display.busy = false;
      fixture.switcher->Tick();
    }
    EXPECT_TRUE(fixture.switcher->ReadyForTouch()) << (library ? "library" : "book");
    EXPECT_EQ(fixture.viewer->Shown(), 0U);
  }
}

TEST(ScreenSwitcher, GivesTheBookViewerThePanelAndWhateverTheApplicationSendsTheScreen) {
  Fixture fixture;
  fixture.Book("book", {LongChapter()});
  bn::core::MemoryByteMap map(fixture.image);
  ScreenSwitcher switcher(fixture.planes, fixture.clock, fixture.storage, fixture.stream, map, "en", kMargin,
                          bn::epub::kBudgetWithoutPsram);
  EXPECT_EQ(switcher.Book().Margin(), kMargin);
  EXPECT_EQ(switcher.WantsLightSleep(), switcher.Book().WantsLightSleep());
  EXPECT_EQ(switcher.SleepAfterUs(), switcher.Book().SleepAfterUs());

  switcher.OpenFirstIfMissing();
  switcher.Start();
  EXPECT_EQ(switcher.Book().CurrentState(), BookViewer::State::kReady);
  Settle(fixture, switcher);
  const std::size_t shown = switcher.Book().Shown();
  EXPECT_GE(shown, 1u);

  switcher.OnInput({.timeUs = fixture.clock.now, .button = Button::kDown, .kind = InputEventKind::kPress});
  switcher.OnInput({.timeUs = fixture.clock.now, .button = Button::kDown, .kind = InputEventKind::kRelease});
  Settle(fixture, switcher);
  EXPECT_EQ(switcher.Book().Shown(), shown + 1);

  EXPECT_FALSE(switcher.Resting());
  switcher.Sleep();
  Settle(fixture, switcher);
  EXPECT_TRUE(switcher.Resting());
  EXPECT_EQ(fixture.display.Count(Op::kSleep), 1u);
}

TEST(ScreenSwitcher, BackFromTheLibraryRestoresTheShownPageAndSavesItsPendingPlace) {
  Fixture fixture;
  fixture.buttonRow = true;
  fixture.drawAhead = true;
  fixture.Book("book", {LongChapter()});
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kDown);
  const auto shown = fixture.Where();
  fixture.Go(Button::kConfirm);
  fixture.Go(Button::kUp);
  fixture.Go(Button::kConfirm);
  ASSERT_NE(fixture.switcher->Library(), nullptr);
  EXPECT_EQ(fixture.switcher->SleepAfterUs(), BookViewer::kSleepAfterUs);
  EXPECT_EQ(fixture.LeftAt("book"), shown);
  fixture.Go(Button::kBack);
  EXPECT_EQ(fixture.switcher->Library(), nullptr);
  EXPECT_FALSE(fixture.viewer->MenuOpen());
  EXPECT_EQ(fixture.Where(), shown);
  fixture.Go(Button::kDown);
  EXPECT_NE(fixture.Where(), shown);
}

TEST(ScreenSwitcher, TheLibraryShowsHowMuchOfTheOpenBookThePageShownReaches) {
  Fixture fixture;
  fixture.buttonRow = true;
  fixture.pageChrome = true;
  fixture.drawAhead = true;  // Makes the viewer also calculate the next page's share.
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
    ASSERT_NE(fixture.switcher->Library(), nullptr);
    shares.push_back(fixture.switcher->Library()->List().Source().MenuTextAt(0, 0).value);
    EXPECT_EQ(shares.back(), (share->exact ? "" : "~") + std::to_string(share->percent) + "%");
    EXPECT_TRUE(fixture.Said("library: the open book's row is saved"));
    fixture.Go(Button::kBack);
  }
  EXPECT_NE(shares.front(), shares.back());
}

TEST(ScreenSwitcher, TheLibraryOpensNoBookAgainWhoseEpubIsStillTheOneThatWasRead) {
  Fixture fixture;
  fixture.pageChrome = true;
  fixture.Book("a", {Short(1), Short(1), Short(1), Short(1)});
  fixture.Book("b", {Short(1), Short(1)});
  fixture.Start();
  fixture.Settle();
  // Leave the first book, and then the second, for the library.
  for (const bool second : {false, true}) {
    if (second) {
      fixture.Go(Button::kDown);
      fixture.Go(Button::kConfirm);
      ASSERT_EQ(fixture.switcher->Library(), nullptr);
      ASSERT_EQ(fixture.BookPlace(), 1U);
    }
    fixture.Go(Button::kDown);
    fixture.storage.reads.clear();
    ASSERT_TRUE(fixture.Choose({"Library"}, true));
    ASSERT_NE(fixture.switcher->Library(), nullptr);
  }
  const auto row = [&fixture](std::size_t at) {
    return fixture.switcher->Library()->List().Source().MenuTextAt(0, at);
  };
  EXPECT_NE(row(0).value, "New");
  EXPECT_NE(row(0).value, "");
  EXPECT_NE(row(1).value, "New");
  EXPECT_FALSE(
      std::ranges::any_of(fixture.storage.reads, [](const auto& read) { return read.path.starts_with("/books/"); }));
}

TEST(ScreenSwitcher, TheLibraryShowsTheOpenBooksCoverAndGivesTheViewerItsPicturesBack) {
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
      ASSERT_TRUE(fixture.Choose({"Library"}, true));
      fixture.Wait(LibraryScreen::kCoverPauseUs);
      const auto* library = fixture.switcher->Library();
      ASSERT_NE(library, nullptr);
      const auto picture = library->List().Source().MenuTextAt(0, 0).picture;
      if (!picture || picture->size.Empty()) {
        FAIL() << "the row shows the cover" << fixture.AllLines();
      }
      fixture.Go(Button::kBack);
      ASSERT_EQ(fixture.switcher->Library(), nullptr);
      fixture.Go(visit % 2 == 0 ? Button::kRight : Button::kLeft);
      EXPECT_GE(bn::test::viewer::PictureTop(fixture, kMargin, 40, 30), 0) << fixture.AllLines();
    }
    EXPECT_EQ(fixture.LinesThatBegin("library: made 1 cover and found 0 in").size(), 1U);
    EXPECT_EQ(fixture.LinesThatBegin("library: made 0 covers and found 1 in").size(), 3U);
  }
}

TEST(ScreenSwitcher, TheLibraryShowsTheCoversOfOtherBooksAndGivesTheViewerItsPicturesBack) {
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
    // The library records the first book when the reader leaves it for the
    // second.
    ASSERT_TRUE(fixture.Choose({"Library", "b"}));
    for (int visit = 0; visit < 3; ++visit) {
      SCOPED_TRACE(visit);
      ASSERT_TRUE(fixture.Choose({"Library"}, true));
      fixture.Wait(LibraryScreen::kCoverPauseUs);
      const auto* library = fixture.switcher->Library();
      ASSERT_NE(library, nullptr);
      EXPECT_TRUE(library->Books().NameAt(0).starts_with('b'));
      for (std::size_t row = 0; row < 2; ++row) {
        const auto picture = library->List().Source().MenuTextAt(0, row).picture;
        EXPECT_TRUE(picture && !picture->size.Empty()) << row << fixture.AllLines();
      }
      fixture.Go(Button::kBack);
      ASSERT_EQ(fixture.switcher->Library(), nullptr);
      // Go to another page of the open book. Each page has a picture.
      fixture.Go(visit % 2 == 0 ? Button::kRight : Button::kLeft);
      EXPECT_GE(bn::test::viewer::PictureTop(fixture, kMargin, 40, 30), 0) << fixture.AllLines();
    }
    EXPECT_FALSE(fixture.LinesThatBegin("library: made 0 covers and found 2 in").empty()) << fixture.AllLines();
  }
}

TEST(ScreenSwitcher, TheLibraryReadsTitlesAndMakesTheCoverInTheSameMemory) {
  Fixture fixture;
  fixture.giveUpMemory = true;
  const std::vector<bn::test::PictureFile> files = {
      {.name = "OEBPS/cover.png", .bytes = bn::test::viewer::LevelsPng(200, 300), .cover = true}};
  const std::vector<bn::test::BookChapter> chapters = {Short(1)};
  ASSERT_TRUE(bn::test::PutPictureBook(fixture.storage, "/books/a.epub", Fixture::BundleOf("a"), files, chapters));
  // The new book on the first page of the library also has a cover. The other
  // new book comes after it.
  fixture.storage.Put("/books/b.epub", bn::test::PackagedEpub("The Second", "Its Author", files));
  fixture.storage.Put("/books/c.epub", bn::test::EpubNamed("The Third", "Its Author"));
  fixture.Start();
  fixture.Settle();
  ASSERT_TRUE(fixture.Choose({"Library"}, true));
  ASSERT_NE(fixture.switcher->Library(), nullptr);
  const auto check = [&fixture](const std::string& title) {
    fixture.Wait(LibraryScreen::kCoverPauseUs);
    const auto row = [&fixture](std::size_t at) {
      return fixture.switcher->Library()->List().Source().MenuTextAt(0, at);
    };
    EXPECT_EQ(fixture.LinesThatBegin("library: made 2 covers and found 0 in").size(), 1U) << fixture.AllLines();
    for (std::size_t at = 0; at < 2; ++at) {
      const auto picture = row(at).picture;
      EXPECT_TRUE(picture && !picture->size.Empty()) << at;
    }
    EXPECT_EQ(row(1).label, title) << fixture.AllLines();
    EXPECT_EQ(fixture.AllLines().find("no memory"), std::string::npos) << fixture.AllLines();
  };
  check("The Second");

  // The library now knows the cover's size, but the cache has lost the cover,
  // and another file has replaced the second book.
  fixture.Stop();
  std::erase_if(fixture.storage.entries,
                [](const auto& entry) { return entry.first.starts_with(bn::reader::kPicturesFolder); });
  fixture.storage.Put("/books/b.epub", bn::test::PackagedEpub("Another Second", "Its Author", files));
  fixture.StartAgain();
  ASSERT_TRUE(fixture.Choose({"Library"}, true));
  ASSERT_NE(fixture.switcher->Library(), nullptr);
  check("Another Second");
}

TEST(ScreenSwitcher, TheLibraryShowsTheOpenBooksProgressAfterTheCardRejectedAWrite) {
  // The card rejects the write of the place when the reader leaves the book.
  // The row's title and author come from the bundle, whose file is open at that
  // time.
  Fixture fixture;
  fixture.buttonRow = true;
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
  ASSERT_NE(fixture.switcher->Library(), nullptr);
  ASSERT_TRUE(fixture.Said("the shelf could not save its place")) << fixture.AllLines();
  EXPECT_EQ(fixture.switcher->Library()->List().Source().MenuTextAt(0, 0).value,
            (share->exact ? "" : "~") + std::to_string(share->percent) + "%");
  EXPECT_TRUE(fixture.Said("library: the open book's row is saved")) << fixture.AllLines();
}

TEST(ScreenSwitcher, QueuedChoiceGoesToTheLibraryAndSleepWaitsForItsRefresh) {
  Fixture fixture;
  fixture.buttonRow = true;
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
  ASSERT_TRUE(fixture.Choose({"Library"}, true));
  ASSERT_NE(fixture.switcher->Library(), nullptr);
  fixture.Press(Button::kUp);
  fixture.TickUntilRefreshing();
  fixture.switcher->Sleep();
  EXPECT_FALSE(fixture.switcher->Resting());
  fixture.Settle();
  EXPECT_TRUE(fixture.switcher->Resting());
  EXPECT_EQ(fixture.display.Count(Op::kSleep), 1U);
}

TEST(ScreenSwitcher, StartsInTheLibraryThenResumesTheFirstBookEvenAtIndexZero) {
  Fixture fixture;
  fixture.openFirst = false;
  fixture.Book("a", {LongChapter()});
  fixture.Book("b", {LongChapter()});
  fixture.Start();
  fixture.Settle();
  ASSERT_NE(fixture.switcher->Library(), nullptr);
  EXPECT_FALSE(fixture.viewer->HasPage());
  fixture.Go(Button::kBack);
  ASSERT_NE(fixture.switcher->Library(), nullptr);
  fixture.Go(Button::kConfirm);
  ASSERT_EQ(fixture.switcher->Library(), nullptr);
  ASSERT_TRUE(fixture.viewer->HasPage());
  fixture.Go(Button::kDown);
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  const auto place = fixture.Where();
  fixture.StartAgain();
  EXPECT_EQ(fixture.switcher->Library(), nullptr);
  EXPECT_EQ(fixture.BookPlace(), 0U);
  EXPECT_EQ(fixture.Where(), place);
}

TEST(ScreenSwitcher, OpensTheSavedBookAndPutsItFirstInTheLibrary) {
  Fixture fixture;
  fixture.openFirst = false;
  // The card has a hundred books, and the reader reads the last one.
  for (int book = 100; book < 199; ++book) {
    fixture.storage.Put(Fixture::EpubOf("book " + std::to_string(book)), {1});
  }
  fixture.Book("book 199", {LongChapter()});
  fixture.Start();
  fixture.Settle();
  ASSERT_NE(fixture.switcher->Library(), nullptr);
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
  EXPECT_EQ(fixture.switcher->Library(), nullptr);
  EXPECT_EQ(fixture.viewer->BookName(), "book 199.epub");
  EXPECT_EQ(fixture.Where(), place);
  ASSERT_TRUE(fixture.Choose({"Library"}, true));
  ASSERT_NE(fixture.switcher->Library(), nullptr);
  EXPECT_EQ(fixture.switcher->Library()->List().Mark(), 0U);
  EXPECT_EQ(fixture.switcher->Library()->Books().NameAt(0), "book 199.epub");
}

// Opens the library on a card with a saved book, and removes the card. Then
// goes through the list until the library must read the card again and loses
// the list.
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
  ASSERT_TRUE(fixture.Choose({"Library"}, true));
  ASSERT_NE(fixture.switcher->Library(), nullptr);
  fixture.storage.TakeOut();
  for (int turn = 0; turn < 25 && fixture.switcher->Library()->List().Source().MenuCount(0) != 0; ++turn) {
    fixture.Go(Button::kRight);
  }
  ASSERT_EQ(fixture.switcher->Library()->List().Source().MenuCount(0), 0U);
}

TEST(ScreenSwitcher, RetryAfterAListingFailsReadsTheReplacementCardsSettings) {
  Fixture replacement;
  replacement.Book("a", {LongChapter()});
  replacement.Book("b", {LongChapter()});
  replacement.Start();
  replacement.Settle();
  ASSERT_TRUE(replacement.Choose({"Library", "b"}));
  ASSERT_TRUE(replacement.ChooseText("Size", "Small"));
  replacement.Wait(BookViewer::kSaveAfterUs + 1000);
  replacement.Stop();

  Fixture fixture;
  ASSERT_NO_FATAL_FAILURE(LoseCardInLibrary(fixture));
  fixture.storage.entries.swap(replacement.storage.entries);
  fixture.storage.PutBack();
  fixture.Go(Button::kConfirm);
  ASSERT_EQ(fixture.switcher->Library(), nullptr);
  EXPECT_TRUE(fixture.viewer->HasPage());
  EXPECT_EQ(fixture.viewer->BookName(), "b.epub");
  EXPECT_EQ(fixture.viewer->Size(), 20);
}

TEST(ScreenSwitcher, RetryOnAFreshCardCannotReturnToThePreviousCardsBook) {
  Fixture replacement;
  replacement.Book("a", {LongChapter()});
  Fixture fixture;
  ASSERT_NO_FATAL_FAILURE(LoseCardInLibrary(fixture));
  fixture.storage.entries.swap(replacement.storage.entries);
  fixture.storage.PutBack();
  fixture.Go(Button::kConfirm);
  ASSERT_NE(fixture.switcher->Library(), nullptr);
  EXPECT_TRUE(fixture.viewer->BookName().empty());
  EXPECT_FALSE(fixture.viewer->HasPage());
  fixture.Go(Button::kBack);
  ASSERT_NE(fixture.switcher->Library(), nullptr);
  fixture.Go(Button::kConfirm);
  EXPECT_TRUE(fixture.viewer->HasPage());
}

TEST(ScreenSwitcher, AListingFailureStopsTheTourWithoutReportingSuccess) {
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

TEST(ScreenSwitcher, ShowsTheBooksFoundOnRetryAndWaitsForAnExplicitChoice) {
  Fixture fixture;
  fixture.openFirst = false;
  fixture.Start();
  fixture.Settle();
  ASSERT_NE(fixture.switcher->Library(), nullptr);
  fixture.Book("a", {LongChapter()});
  fixture.Book("b", {LongChapter()});
  fixture.Go(Button::kConfirm);
  ASSERT_NE(fixture.switcher->Library(), nullptr);
  EXPECT_FALSE(fixture.viewer->HasPage());
  fixture.Go(Button::kDown);
  fixture.Go(Button::kConfirm);
  EXPECT_EQ(fixture.BookPlace(), 1U);
  EXPECT_TRUE(fixture.viewer->HasPage());
}

// Returns the settings on the card.
ReaderSettings SettingsOnCard(Fixture& fixture) {
  bn::reader::SettingsFile file(fixture.storage);
  const auto read = file.Read(bn::reader::kSettingsPath);
  if (!read) {
    ADD_FAILURE() << "the card has no settings";
    return {};
  }
  return *read;
}

TEST(ScreenSwitcher, GoesFromABookToTheLibraryItsSettingsAndBackToThePage) {
  Fixture fixture;
  fixture.Book("book", {LongChapter()});
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kDown);
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  const auto place = fixture.Where();
  const auto page = fixture.display.shownLevels;
  ASSERT_TRUE(fixture.Choose({"Library"}, true));
  ASSERT_NE(fixture.switcher->Library(), nullptr);
  EXPECT_EQ(fixture.switcher->Settings(), nullptr);
  const std::size_t rows = fixture.LinesThatBegin("library: the open book's row is saved").size();

  fixture.Go(Button::kRight);
  EXPECT_EQ(fixture.switcher->Library(), nullptr);
  const SettingsScreen* settings = fixture.switcher->Settings();
  ASSERT_NE(settings, nullptr);
  EXPECT_TRUE(fixture.switcher->Idle());
  EXPECT_FALSE(fixture.switcher->Resting());
  EXPECT_FALSE(fixture.switcher->WorkWaiting());
  EXPECT_EQ(fixture.switcher->SleepAfterUs(), fixture.viewer->SleepAfterUs());
  // A choice in the settings also applies to the open book, and the card has it
  // at once.
  fixture.Go(Button::kConfirm);
  fixture.Go(Button::kDown);
  fixture.Go(Button::kConfirm);
  EXPECT_EQ(SettingsOnCard(fixture).sleepScreen, SleepScreen::kBand);
  EXPECT_EQ(SettingsOnCard(fixture).Book(), "/books/book.epub");

  fixture.Go(Button::kBack);
  EXPECT_EQ(fixture.switcher->Settings(), nullptr);
  ASSERT_NE(fixture.switcher->Library(), nullptr);
  EXPECT_EQ(fixture.switcher->Library()->List().Mark(), 0U);
  EXPECT_EQ(fixture.LinesThatBegin("library: the open book's row is saved").size(), rows)
      << "nothing about the book has changed";
  fixture.Go(Button::kBack);
  EXPECT_EQ(fixture.switcher->Library(), nullptr);
  EXPECT_EQ(fixture.Where(), place);
  EXPECT_EQ(fixture.display.shownLevels, page);
  // The device sleeps with the sleep screen that the reader chose.
  fixture.switcher->Sleep();
  fixture.Settle();
  EXPECT_NE(fixture.display.shownLevels, page);
  EXPECT_TRUE(fixture.Said("a band over the page")) << fixture.AllLines();
}

TEST(ScreenSwitcher, NamesTheDeviceInTheSettingsAboutList) {
  Fixture fixture;
  fixture.Book("book", {LongChapter()});
  fixture.Start();
  fixture.switcher->NameDevice("Xteink X4", "00:00:5E:00:53:01");
  fixture.Settle();
  ASSERT_TRUE(fixture.Choose({"Library"}, true));
  fixture.Go(Button::kRight);
  ASSERT_NE(fixture.switcher->Settings(), nullptr);
  // Down moves past Sleep screen, the only setting of this device.
  fixture.Go(Button::kDown);
  fixture.Go(Button::kConfirm);
  const bn::ui::ControlMenu& menu = fixture.switcher->Settings()->Menu();
  ASSERT_EQ(menu.Title(), "About");
  ASSERT_GT(menu.Count(), 5U);
  EXPECT_EQ(menu.TextAt(2).second, "Xteink X4");
  EXPECT_EQ(menu.TextAt(3).second, "00:00:5E:00:53:01");
  EXPECT_EQ(menu.TextAt(4).label, "Fonts");
}

TEST(ScreenSwitcher, OpensTheLibraryAtBackOnAPageAndShowsThePageAgainAtBackThere) {
  Fixture fixture;
  fixture.Book("book", {LongChapter()});
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kDown);
  const auto where = fixture.Where();
  const std::vector<std::uint8_t> page = fixture.display.shown;
  for (int times = 0; times < 2; ++times) {
    fixture.Go(Button::kBack);
    ASSERT_NE(fixture.switcher->Library(), nullptr);
    EXPECT_NE(fixture.display.shown, page);
    fixture.Go(Button::kBack);
    ASSERT_EQ(fixture.switcher->Library(), nullptr);
    EXPECT_EQ(fixture.Where(), where);
    EXPECT_EQ(fixture.display.shown, page);
  }
  // The page takes presses again.
  fixture.Go(Button::kDown);
  EXPECT_NE(fixture.Where(), where);
}

TEST(ScreenSwitcher, StaysInTheBookAtMoreBacksThanTheMenuOrTheLibraryNeeds) {
  Fixture fixture;
  fixture.Book("book", {LongChapter()});
  fixture.Start();
  fixture.Settle();
  // From the menu's top list, and then from the library.
  ASSERT_TRUE(fixture.Choose({}, true));
  fixture.Press(Button::kBack);
  fixture.Press(Button::kBack);
  fixture.Settle();
  EXPECT_FALSE(fixture.viewer->MenuOpen());
  EXPECT_EQ(fixture.switcher->Library(), nullptr);
  fixture.Go(Button::kBack);
  ASSERT_NE(fixture.switcher->Library(), nullptr);
  fixture.Press(Button::kBack);
  fixture.Press(Button::kBack);
  fixture.Settle();
  EXPECT_EQ(fixture.switcher->Library(), nullptr);
  EXPECT_TRUE(fixture.viewer->HasPage());
}

TEST(ScreenSwitcher, HandsPressesFromTheLibraryToTheSettingsAndBack) {
  Fixture fixture;
  fixture.Book("book", {LongChapter()});
  fixture.Start();
  fixture.Settle();
  ASSERT_TRUE(fixture.Choose({"Library"}, true));
  // Right opens the settings, Confirm opens the list of sleep screens, and Down
  // marks the second.
  fixture.Press(Button::kRight);
  fixture.Press(Button::kConfirm);
  fixture.Press(Button::kDown);
  fixture.Settle();
  ASSERT_NE(fixture.switcher->Settings(), nullptr);
  EXPECT_EQ(fixture.switcher->Settings()->Menu().Title(), "Sleep screen");
  EXPECT_EQ(fixture.switcher->Settings()->Menu().Mark(), 1U);
  // Back twice leads to the library, and once more to the book.
  fixture.Press(Button::kBack);
  fixture.Press(Button::kBack);
  fixture.Press(Button::kBack);
  fixture.Settle();
  EXPECT_EQ(fixture.switcher->Settings(), nullptr);
  EXPECT_EQ(fixture.switcher->Library(), nullptr);
  EXPECT_TRUE(fixture.viewer->HasPage());
}

TEST(ScreenSwitcher, GoesFromTabToTabAtTapsWithoutTheMark) {
  Fixture fixture;
  fixture.buttonRow = false;
  fixture.Book("book", {LongChapter()});
  fixture.Start();
  fixture.Settle();
  ASSERT_TRUE(fixture.Choose({"Library"}, true));
  fixture.TouchAt(fixture.viewer->PageWidth() / 2, 1);
  fixture.Settle();
  ASSERT_NE(fixture.switcher->Settings(), nullptr);
  EXPECT_FALSE(fixture.switcher->Settings()->Menu().Lists().Frame().mark);
  fixture.TouchAt(fixture.viewer->PageWidth() / 4, 1);
  fixture.Settle();
  ASSERT_NE(fixture.switcher->Library(), nullptr);
  EXPECT_TRUE(fixture.switcher->Library()->Spots().back);
}

TEST(ScreenSwitcher, KeepsWhatTheReaderSetsBeforeAnyBookIsOpen) {
  Fixture fixture;
  fixture.openFirst = false;
  fixture.Book("book", {LongChapter()});
  fixture.Start();
  fixture.Settle();
  ASSERT_NE(fixture.switcher->Library(), nullptr);
  fixture.Go(Button::kRight);
  ASSERT_NE(fixture.switcher->Settings(), nullptr);
  fixture.Go(Button::kConfirm);
  fixture.Go(Button::kDown);
  fixture.Go(Button::kConfirm);
  fixture.switcher->Sleep();
  fixture.Settle();
  EXPECT_TRUE(fixture.switcher->Resting());

  fixture.StartAgain();
  ASSERT_NE(fixture.switcher->Library(), nullptr) << "the settings name no book";
  EXPECT_EQ(fixture.switcher->Device().SleepScreenChosen(), SleepScreen::kBand);
  fixture.Go(Button::kConfirm);
  ASSERT_TRUE(fixture.viewer->HasPage());
  EXPECT_EQ(fixture.viewer->Size(), 30) << "text starts at the size it always does";
}

TEST(ScreenSwitcher, SavesASwitchOfTheLightWhenItSleepsInTheSettings) {
  Fixture fixture;
  bn::test::FakeLight light;
  light.level = bn::core::LightAt(40);
  fixture.light = &light;
  fixture.Book("book", {LongChapter()});
  fixture.Start();
  fixture.Settle();
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  ASSERT_TRUE(fixture.Choose({"Library"}, true));
  fixture.Go(Button::kRight);
  ASSERT_NE(fixture.switcher->Settings(), nullptr);
  Screen& screen = *fixture.switcher;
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

// Puts three books on the card, each with titles for its first three chapters.
// The reader opens the second book, goes to the chapter titled `part`, and
// leaves the book for the library.
void LeaveABookForTheLibrary(Fixture& fixture, const std::string& part = "The Second Part") {
  fixture.openFirst = false;
  fixture.pageChrome = true;
  for (const std::string name : {"a", "b", "c"}) {
    const std::vector<bn::test::PictureFile> files = {
        {.name = "OEBPS/cover.png", .bytes = bn::test::viewer::LevelsPng(200, 300), .cover = true}};
    const std::vector<bn::test::BookChapter> chapters = {Short(1), Short(1), Short(1), Short(1)};
    const bn::test::BookTables tables = {
        .title = "The Book " + name,
        .contents = {{.depth = 0, .document = 0, .id = "", .label = "The First Part"},
                     {.depth = 0, .document = 1, .id = "", .label = part},
                     {.depth = 0, .document = 2, .id = "", .label = "The Third Part"}}};
    ASSERT_TRUE(bn::test::PutPictureBook(fixture.storage, "/books/" + name + ".epub", Fixture::BundleOf(name), files,
                                         chapters, true, tables));
  }
  fixture.Start();
  fixture.Settle();
  ASSERT_NE(fixture.switcher->Library(), nullptr);
  fixture.ChooseItem(1);
  ASSERT_EQ(fixture.viewer->BookName(), "b.epub");
  fixture.Go(Button::kDown);
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  ASSERT_TRUE(fixture.Choose({"Library"}, true));
  ASSERT_NE(fixture.switcher->Library(), nullptr);
  fixture.Wait(LibraryScreen::kCoverPauseUs);
}

// Opens Settings or Stats from the library with a tap on its tab. In a library
// of several pages, Right turns the page instead.
void TapTab(Fixture& fixture, LibraryTab tab) {
  const std::int32_t width = fixture.viewer->PageWidth();
  fixture.TouchAt(tab == LibraryTab::kSettings ? width / 2 : width * 5 / 6, 5);
  fixture.Settle();
  ASSERT_NE(fixture.switcher->Settings(), nullptr);
}

void SleepAndWake(Fixture& fixture) {
  fixture.switcher->Sleep();
  fixture.Settle();
  ASSERT_TRUE(fixture.switcher->Resting());
  fixture.StartAgain();
}

bn::ui::MenuText RowOf(const Fixture& fixture, std::size_t at) {
  return fixture.switcher->Library()->List().Source().MenuTextAt(0, at);
}

// Checks that the row of the last book, with its cover, is as it was before the
// sleep.
void ExpectTheSameRow(Fixture& fixture, const bn::ui::MenuText& before) {
  fixture.Wait(LibraryScreen::kCoverPauseUs);
  ASSERT_NE(fixture.switcher->Library(), nullptr);
  const bn::ui::MenuText after = RowOf(fixture, 0);
  EXPECT_EQ(after.label, before.label);
  EXPECT_EQ(after.second, before.second);
  EXPECT_EQ(after.third, before.third);
  EXPECT_EQ(after.value, before.value);
  EXPECT_EQ(after.percent, before.percent);
  EXPECT_EQ(after.picture, before.picture);
}

// Checks that the library shows the book "b" first, under its heading, with the
// mark on it.
void ExpectTheLastBookFirst(const Fixture& fixture) {
  const LibraryScreen* library = fixture.switcher->Library();
  ASSERT_NE(library, nullptr) << fixture.AllLines();
  EXPECT_FALSE(fixture.viewer->HasPage());
  EXPECT_EQ(library->Books().NameAt(0), "b.epub");
  EXPECT_EQ(library->Books().NameAt(1), "a.epub");
  EXPECT_EQ(library->List().Mark(), 0U);
  EXPECT_TRUE(library->List().Source().MenuItemAt(0, 0).current);
  EXPECT_EQ(library->List().Source().MenuHeadingAt(0, 0).text, "Continue");
}

TEST(ScreenSwitcher, WakesInTheLibraryWhereItSleptAndGoesOnWithTheLastBook) {
  // The reader returns to the book with Confirm on its row, or with Back.
  for (const Button button : {Button::kConfirm, Button::kBack}) {
    Fixture fixture;
    ASSERT_NO_FATAL_FAILURE(LeaveABookForTheLibrary(fixture));
    const auto place = fixture.LeftAt("b");
    const bn::ui::MenuText before = RowOf(fixture, 0);
    ASSERT_NO_FATAL_FAILURE(SleepAndWake(fixture));
    ASSERT_NO_FATAL_FAILURE(ExpectTheLastBookFirst(fixture));
    EXPECT_EQ(before.label, "The Book b");
    EXPECT_EQ(before.third, "The Second Part");
    EXPECT_TRUE(before.percent.has_value());
    EXPECT_TRUE(before.picture && !before.picture->size.Empty());
    ASSERT_NO_FATAL_FAILURE(ExpectTheSameRow(fixture, before));
    EXPECT_TRUE(fixture.Said("library: made 0 covers and found 1 in ")) << fixture.AllLines();

    fixture.Go(button);
    EXPECT_EQ(fixture.switcher->Library(), nullptr);
    EXPECT_EQ(fixture.viewer->BookName(), "b.epub");
    EXPECT_EQ(fixture.Where(), place);
    // After the reader returns to the book, the device wakes in the book.
    fixture.Wait(BookViewer::kSaveAfterUs + 1000);
    EXPECT_FALSE(SettingsOnCard(fixture).inLibrary);
    EXPECT_EQ(SettingsOnCard(fixture).Part(), "");
    ASSERT_NO_FATAL_FAILURE(SleepAndWake(fixture));
    EXPECT_EQ(fixture.switcher->Library(), nullptr);
    EXPECT_EQ(fixture.Where(), place);
  }
}

TEST(ScreenSwitcher, WakesInTheLibraryAsOftenAsItSleepsThere) {
  Fixture fixture;
  ASSERT_NO_FATAL_FAILURE(LeaveABookForTheLibrary(fixture));
  const bn::ui::MenuText before = RowOf(fixture, 0);
  for (int night = 0; night < 3; ++night) {
    SCOPED_TRACE(night);
    ASSERT_NO_FATAL_FAILURE(SleepAndWake(fixture));
    ASSERT_NO_FATAL_FAILURE(ExpectTheLastBookFirst(fixture));
    ASSERT_NO_FATAL_FAILURE(ExpectTheSameRow(fixture, before));
    EXPECT_TRUE(SettingsOnCard(fixture).inLibrary);
  }
  fixture.switcher->Sleep();
  fixture.Settle();
  EXPECT_FALSE(fixture.Said("book: its settings are saved")) << "the card has them already";
}

TEST(ScreenSwitcher, WakesWithTheSameRowWhereItsPartHasALongTitleOrNone) {
  // The row keeps only the start of a long title. Here, the limit falls inside
  // a character.
  const std::string longTitle = std::string(ReaderSettings::kMostPartBytes - 1, 'n') + "\xC3\xA9 and more";
  for (const std::string& part : {longTitle, std::string()}) {
    SCOPED_TRACE(part);
    Fixture fixture;
    ASSERT_NO_FATAL_FAILURE(LeaveABookForTheLibrary(fixture, part));
    const bn::ui::MenuText before = RowOf(fixture, 0);
    EXPECT_EQ(before.third.empty(), part.empty());
    ASSERT_NO_FATAL_FAILURE(SleepAndWake(fixture));
    ASSERT_NO_FATAL_FAILURE(ExpectTheSameRow(fixture, before));
  }
}

TEST(ScreenSwitcher, WakesWithTheSameRowWhereItSleepsAsTheLibraryOpens) {
  std::vector<bn::ui::MenuText> rows;
  for (const bool atOnce : {false, true}) {
    Fixture fixture;
    fixture.buttonRow = false;
    ASSERT_NO_FATAL_FAILURE(LeaveABookForTheLibrary(fixture));
    // The reader returns to the book, reads on into its next part, and leaves
    // it again. The device goes to sleep after the library has shown a page, or
    // before.
    fixture.Go(Button::kBack);
    fixture.Go(Button::kDown);
    fixture.Wait(BookViewer::kSaveAfterUs + 1000);
    ASSERT_TRUE(fixture.Choose({}, true));
    fixture.TouchLibrary();
    for (int turn = 0; turn < 1000 && fixture.switcher->Library() == nullptr; ++turn) {
      fixture.display.busy = false;
      fixture.switcher->Tick();
    }
    ASSERT_NE(fixture.switcher->Library(), nullptr);
    if (!atOnce) {
      fixture.Settle();
    }
    ASSERT_NO_FATAL_FAILURE(SleepAndWake(fixture));
    ASSERT_NO_FATAL_FAILURE(ExpectTheLastBookFirst(fixture));
    rows.push_back(RowOf(fixture, 0));
  }
  EXPECT_EQ(rows[0].third, "The Third Part");
  EXPECT_EQ(rows[1].third, rows[0].third);
  EXPECT_EQ(rows[1].value, rows[0].value);
  EXPECT_EQ(rows[1].percent, rows[0].percent);
}

TEST(ScreenSwitcher, WakesInALongLibraryWithNextForAFingerOnADeviceWithoutARowOfButtons) {
  using Part = bn::ui::PartSpots::Part;
  Fixture fixture;
  fixture.buttonRow = false;
  for (int book = 10; book < 30; ++book) {
    fixture.storage.Put("/books/more " + std::to_string(book) + ".epub",
                        bn::test::Epub(bn::test::BookOfChapters(1, 1)));
  }
  ASSERT_NO_FATAL_FAILURE(LeaveABookForTheLibrary(fixture));
  ASSERT_NO_FATAL_FAILURE(SleepAndWake(fixture));
  const LibraryScreen* const library = fixture.switcher->Library();
  ASSERT_NE(library, nullptr) << fixture.AllLines();
  ASSERT_TRUE(library->Spots().parts.Has(Part::kLater));
  EXPECT_FALSE(library->Spots().parts.Has(Part::kEarlier));
  fixture.TouchAt(fixture.viewer->PageWidth() * 3 / 4, fixture.viewer->PageHeight() - 5);
  fixture.Settle();
  ASSERT_EQ(fixture.switcher->Library(), library);
  EXPECT_TRUE(library->Spots().parts.Has(Part::kEarlier));
}

TEST(ScreenSwitcher, ReturnsToTheLibrarysPageAfterSleepOrAnotherTabButNotAfterABook) {
  Fixture fixture;
  for (int book = 10; book < 50; ++book) {
    fixture.storage.Put("/books/more " + std::to_string(book) + ".epub",
                        bn::test::Epub(bn::test::BookOfChapters(1, 1)));
  }
  ASSERT_NO_FATAL_FAILURE(LeaveABookForTheLibrary(fixture));
  fixture.Go(Button::kRight);
  fixture.Go(Button::kRight);
  fixture.Go(Button::kDown);
  const auto shown = [&fixture]() { return fixture.switcher->Library()->List().ShownPage(); };
  const std::size_t mark = fixture.switcher->Library()->List().Mark();
  const std::string first(fixture.switcher->Library()->Books().NameAt(shown().first));
  ASSERT_EQ(shown().number, 2U);
  const auto expectThePage = [&] {
    ASSERT_NE(fixture.switcher->Library(), nullptr) << fixture.AllLines();
    EXPECT_EQ(shown().number, 2U);
    EXPECT_EQ(fixture.switcher->Library()->List().Mark(), mark);
    EXPECT_EQ(fixture.switcher->Library()->Books().NameAt(shown().first), first);
    EXPECT_TRUE(fixture.switcher->Library()->Books().OpenFirst());
  };

  ASSERT_NO_FATAL_FAILURE(SleepAndWake(fixture));
  ASSERT_NO_FATAL_FAILURE(expectThePage());
  ASSERT_NO_FATAL_FAILURE(TapTab(fixture, LibraryTab::kSettings));
  fixture.Go(Button::kBack);
  ASSERT_NO_FATAL_FAILURE(expectThePage());
  ASSERT_NO_FATAL_FAILURE(TapTab(fixture, LibraryTab::kSettings));
  ASSERT_NO_FATAL_FAILURE(SleepAndWake(fixture));
  ASSERT_NO_FATAL_FAILURE(expectThePage());

  // After a book, the library starts at its first page.
  fixture.Go(Button::kBack);
  ASSERT_EQ(fixture.viewer->BookName(), "b.epub");
  fixture.Go(Button::kBack);
  ASSERT_NE(fixture.switcher->Library(), nullptr);
  EXPECT_EQ(shown().number, 0U);
  EXPECT_EQ(fixture.switcher->Library()->List().Mark(), 0U);
  EXPECT_EQ(fixture.switcher->Library()->Books().NameAt(0), "b.epub");
}

TEST(ScreenSwitcher, OpensAnotherBookAfterItWakesInTheLibrary) {
  Fixture fixture;
  ASSERT_NO_FATAL_FAILURE(LeaveABookForTheLibrary(fixture));
  ASSERT_NO_FATAL_FAILURE(SleepAndWake(fixture));
  fixture.Go(Button::kDown);
  fixture.Go(Button::kConfirm);
  ASSERT_TRUE(fixture.viewer->HasPage());
  EXPECT_EQ(fixture.viewer->BookName(), "a.epub");
  // In the library, that book now comes first, and Back leads to it.
  ASSERT_TRUE(fixture.Choose({"Library"}, true));
  ASSERT_NE(fixture.switcher->Library(), nullptr);
  EXPECT_EQ(fixture.switcher->Library()->Books().NameAt(0), "a.epub");
  EXPECT_EQ(fixture.switcher->Library()->Books().NameAt(1), "b.epub");
  EXPECT_EQ(RowOf(fixture, 0).third, "The First Part");
  fixture.Go(Button::kBack);
  EXPECT_EQ(fixture.viewer->BookName(), "a.epub");
  EXPECT_EQ(fixture.LinesThatBegin("book: a.epub: 4 chapters").size(), 1U) << "the book is still open";
}

TEST(ScreenSwitcher, WakesInTheLibraryAfterSleepInTheSettingsOrTheStatistics) {
  for (const LibraryTab tab : {LibraryTab::kSettings, LibraryTab::kStats}) {
    Fixture fixture;
    ASSERT_NO_FATAL_FAILURE(LeaveABookForTheLibrary(fixture));
    const bn::ui::MenuText before = RowOf(fixture, 0);
    ASSERT_NO_FATAL_FAILURE(TapTab(fixture, tab));
    ASSERT_NO_FATAL_FAILURE(SleepAndWake(fixture));
    ASSERT_NO_FATAL_FAILURE(ExpectTheLastBookFirst(fixture));
    ASSERT_NO_FATAL_FAILURE(ExpectTheSameRow(fixture, before));

    // The other tabs do not change the last book, even after a choice there.
    ASSERT_NO_FATAL_FAILURE(TapTab(fixture, LibraryTab::kSettings));
    fixture.Go(Button::kConfirm);
    fixture.Go(Button::kDown);
    fixture.Go(Button::kConfirm);
    EXPECT_EQ(SettingsOnCard(fixture).sleepScreen, SleepScreen::kBand);
    EXPECT_TRUE(SettingsOnCard(fixture).inLibrary);
    fixture.Go(Button::kBack);
    ASSERT_NO_FATAL_FAILURE(ExpectTheLastBookFirst(fixture));
    ASSERT_NO_FATAL_FAILURE(ExpectTheSameRow(fixture, before));
    fixture.Go(Button::kBack);
    EXPECT_EQ(fixture.viewer->BookName(), "b.epub");
  }
}

TEST(ScreenSwitcher, RequestsSleepFromTheSettingsAndTheBooksMenuIfThePowerKeyOnlyWakes) {
  Fixture fixture;
  ASSERT_NO_FATAL_FAILURE(LeaveABookForTheLibrary(fixture));
  fixture.switcher->SetPowerControls({.key = bn::core::PowerKey::kWakeOnly});
  Screen& screen = *fixture.switcher;
  // Tap the Settings tab. In a library of several pages, Right turns the page
  // instead.
  fixture.TouchAt(fixture.viewer->PageWidth() / 2, 5);
  fixture.Settle();
  ASSERT_NE(fixture.switcher->Settings(), nullptr);
  const bn::ui::ControlMenu& settings = fixture.switcher->Settings()->Menu();
  for (std::size_t row = 1; row < settings.Count() && settings.TextAt(settings.Mark()).label != "Sleep"; ++row) {
    fixture.Go(Button::kDown);
  }
  ASSERT_EQ(settings.TextAt(settings.Mark()).label, "Sleep");
  EXPECT_FALSE(screen.TakeSleepRequest());
  fixture.Go(Button::kConfirm);
  EXPECT_TRUE(screen.TakeSleepRequest());
  EXPECT_FALSE(screen.TakeSleepRequest());
  EXPECT_NE(fixture.switcher->Settings(), nullptr);

  fixture.Go(Button::kBack);
  fixture.Go(Button::kBack);
  ASSERT_TRUE(fixture.viewer->HasPage());
  fixture.Go(Button::kConfirm);
  fixture.Go(Button::kUp);
  ASSERT_EQ(fixture.viewer->ShownMenuLabel(fixture.viewer->ShownMenuMark()), "Sleep");
  fixture.Go(Button::kConfirm);
  EXPECT_TRUE(screen.TakeSleepRequest());
  EXPECT_FALSE(screen.TakeSleepRequest());
}

TEST(ScreenSwitcher, WakesInTheLibraryWithoutALastBookThatTheCardNoLongerHolds) {
  Fixture fixture;
  ASSERT_NO_FATAL_FAILURE(LeaveABookForTheLibrary(fixture));
  fixture.switcher->Sleep();
  fixture.Settle();
  fixture.Stop();
  ASSERT_EQ(fixture.storage.Remove("/books/b.epub"), bn::core::StorageStatus::kOk);
  fixture.StartAgain();
  const LibraryScreen* library = fixture.switcher->Library();
  ASSERT_NE(library, nullptr);
  EXPECT_EQ(library->Books().NameAt(0), "a.epub");
  EXPECT_FALSE(library->List().Source().MenuItemAt(0, 0).current);
  fixture.Go(Button::kBack);
  EXPECT_NE(fixture.switcher->Library(), nullptr) << "there is no book to go back to";
}

TEST(ScreenSwitcher, StartsAnAutomatedTestWithTheSavedBookAlsoAfterSleepInTheLibrary) {
  Fixture fixture;
  ASSERT_NO_FATAL_FAILURE(LeaveABookForTheLibrary(fixture));
  fixture.openFirst = true;
  ASSERT_NO_FATAL_FAILURE(SleepAndWake(fixture));
  EXPECT_EQ(fixture.switcher->Library(), nullptr);
  EXPECT_TRUE(fixture.viewer->HasPage());
  EXPECT_EQ(fixture.viewer->BookName(), "b.epub");
}

TEST(ScreenSwitcher, WakesInTheBookThatTheReaderChoseJustBeforeSleep) {
  Fixture fixture;
  ASSERT_NO_FATAL_FAILURE(LeaveABookForTheLibrary(fixture));
  ASSERT_NO_FATAL_FAILURE(SleepAndWake(fixture));
  fixture.Press(Button::kConfirm);
  for (int turn = 0; turn < 1000 && fixture.switcher->Library() != nullptr; ++turn) {
    fixture.display.busy = false;
    fixture.switcher->Tick();
  }
  ASSERT_EQ(fixture.switcher->Library(), nullptr);
  ASSERT_NO_FATAL_FAILURE(SleepAndWake(fixture));
  EXPECT_EQ(fixture.switcher->Library(), nullptr);
  EXPECT_EQ(fixture.viewer->BookName(), "b.epub");
}

TEST(ScreenSwitcher, SavesNothingAsItSleepsOnTheCardsWarning) {
  Fixture fixture;
  ASSERT_NO_FATAL_FAILURE(LeaveABookForTheLibrary(fixture));
  fixture.storage.blocked = true;
  FinishWarning(fixture);
  ASSERT_TRUE(fixture.switcher->Library()->CardWarning());
  const int writes = fixture.storage.writes;
  fixture.switcher->Sleep();
  FinishWarning(fixture);
  EXPECT_TRUE(fixture.switcher->Resting());
  EXPECT_EQ(fixture.storage.writes, writes);
}

TEST(ScreenSwitcher, BlockedInTheSettingsShowsTheWarningAlsoWhenSleepIsPending) {
  for (const bool sleeping : {false, true}) {
    Fixture fixture;
    fixture.Book("book", {LongChapter()});
    fixture.Start();
    fixture.Settle();
    ASSERT_TRUE(fixture.Choose({"Library"}, true));
    fixture.Go(Button::kRight);
    ASSERT_NE(fixture.switcher->Settings(), nullptr);
    if (sleeping) {
      fixture.switcher->Sleep();
    }
    fixture.storage.blocked = true;
    FinishWarning(fixture);
    EXPECT_EQ(fixture.switcher->Settings(), nullptr);
    ASSERT_NE(fixture.switcher->Library(), nullptr);
    EXPECT_TRUE(fixture.switcher->Library()->CardWarning());
    EXPECT_TRUE(fixture.Said("library: Memory card incompatible"));
    EXPECT_EQ(fixture.switcher->Resting(), sleeping);
  }
}

}  // namespace
