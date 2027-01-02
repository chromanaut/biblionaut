#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "app/screen_switcher.h"
#include "books/card_paths.h"
#include "bundle_builder.h"
#include "epub/bundle.h"
#include "epub/css.h"
#include "epub/place_file.h"
#include "epub/segment.h"
#include "font_image.h"
#include "job_fakes.h"
#include "picture_books.h"
#include "reader/book_viewer.h"
#include "storage_fakes.h"
#include "test_books.h"
#include "viewer_fixture.h"

// The chapters that the viewer imports ahead.

namespace {

using bn::core::Button;
using bn::core::RefreshMode;
using bn::epub::ChapterState;
using bn::epub::SavedPlace;
using bn::reader::BookViewer;
using bn::test::viewer::Fixture;
using bn::test::viewer::SteppingClock;
using State = BookViewer::State;

// ---- Chapters imported ahead ----

using ImportReach = BookViewer::ImportReach;

// Runs turns until the viewer begins an import ahead, without a rest. The test
// then checks whether it has.
void TickUntilImportingAhead(Fixture& fixture) {
  for (int turn = 0; turn < 100000 && !fixture.viewer->ImportingAhead(); ++turn) {
    fixture.display.busy = false;
    fixture.viewer->Tick();
  }
}

// Waits until the viewer may import ahead, and then runs the loop, with the
// panel at rest, until the viewer has begun.
void RestUntilImportingAhead(Fixture& fixture) {
  fixture.clock.now += BookViewer::kImportAheadAfterUs;
  TickUntilImportingAhead(fixture);
}

// Lets the viewer import ahead from now on, and runs the loop until it begins.
// With PSRAM, the viewer would otherwise begin as soon as it has shown a page.
void BeginImportingAhead(Fixture& fixture) {
  fixture.viewer->ImportAhead(ImportReach::kRestOfBook);
  RestUntilImportingAhead(fixture);
}

// Saves a place at the start of chapter `chapter` of the book "book".
void LeaveBookIn(Fixture& fixture, std::size_t chapter) {
  SavedPlace place;
  bn::epub::PlaceTheBook(fixture.AboutOf("book"), place);
  place.chapter = static_cast<std::uint32_t>(chapter);
  ASSERT_EQ(bn::core::MakeDirectories(fixture.storage, bn::reader::kPlaceFolder), bn::core::StorageStatus::kOk);
  bn::epub::PlaceFile file(fixture.storage);
  ASSERT_EQ(file.Write(Fixture::PlaceOf("book"), place), bn::epub::PlaceStatus::kOk);
}

// Runs `turns` turns of the loop with the panel at rest. Each reading of the
// clock advances it by 10 ms, so each turn does one step of the importer.
void TickSlowly(Fixture& fixture, int turns) {
  fixture.clock.step = 10'000;
  for (int turn = 0; turn < turns; ++turn) {
    fixture.display.busy = false;
    fixture.viewer->Tick();
  }
  fixture.clock.step = SteppingClock{}.step;
}

// Puts a book of two chapters on the card, of which only the first is imported.
// The first has `lines` lines. The importer takes many steps for the second.
void WithALongSecondChapter(Fixture& fixture, std::size_t lines) {
  std::vector<bn::test::BookFile> files = bn::test::BookOfChapters(2, lines, "xx xx xx xx");
  for (bn::test::BookFile& file : files) {
    if (file.name == "OPS/text/c1.xhtml") {
      const std::size_t from = file.contents.find("<p>");
      std::string more;
      for (int i = 0; i < 4000; ++i) {
        more += "<p>xx xx xx xx</p>\n";
      }
      file.contents.insert(from, more);
    }
  }
  fixture.storage.Put("/books/book.epub", bn::test::Epub(files));
  fixture.EpubBook("book", "/books/book.epub", 2, lines, {0});
}

// Runs the loop as TickSlowly() does, until the importer has written part of a
// chapter into the bundle of the book `name`. `made` is the size of the bundle
// before that.
void TickUntilWritten(Fixture& fixture, const std::string& name, std::size_t made) {
  const std::string bundle = Fixture::BundleOf(name);
  fixture.clock.step = 10'000;
  for (int turn = 0; turn < 10000 && fixture.storage.Contents(bundle).size() == made; ++turn) {
    fixture.display.busy = false;
    fixture.viewer->Tick();
  }
  fixture.clock.step = SteppingClock{}.step;
}

// Returns how many logged lines are equal to `line`.
std::size_t CountSaid(const Fixture& fixture, const std::string& line) {
  const std::vector<std::string> lines = fixture.Lines();
  return static_cast<std::size_t>(std::count(lines.begin(), lines.end(), line));
}

TEST(BookViewer, TakesOverTheChapterWaitingOnTheWorkerWhenTheReaderTurnsToIt) {
  bn::test::ControlledJobs worker;
  worker.held = true;
  worker.wakes = true;
  Fixture fixture;
  auto files = bn::test::BookOfChapters(2, 5);
  for (auto& file : files) {
    if (file.name == "OPS/text/c1.xhtml") {
      file.contents.insert(file.contents.find("<p>"), 10000, ' ');
    }
  }
  fixture.storage.Put("/books/book.epub", bn::test::Epub(files));
  fixture.EpubBook("book", "/books/book.epub", 2, 5, {0});
  fixture.Start();
  fixture.Settle();
  fixture.viewer->UseImportJobs(worker);
  BeginImportingAhead(fixture);
  for (int turn = 0; turn < 1000 && worker.polls == 0; ++turn) {
    fixture.display.busy = false;
    fixture.viewer->Tick();
  }
  ASSERT_EQ(worker.polls, 1U) << fixture.AllLines();
  EXPECT_FALSE(fixture.viewer->WorkWaiting());
  EXPECT_FALSE(fixture.viewer->Idle());
  fixture.Press(Button::kDown);
  worker.held = false;
  fixture.Settle();
  EXPECT_EQ(fixture.Where(), "chapter 2 at 0+0") << fixture.AllLines();
  EXPECT_EQ(fixture.StateOf("book", 1), ChapterState::kWhole);
  EXPECT_EQ(worker.pending, nullptr);
  EXPECT_GT(worker.submitted, 1U);
  EXPECT_EQ(fixture.viewer->ImportsAheadAbandoned(), 0U);
}

TEST(BookViewer, ImportsTheNextChapterAheadOnceThePageHasRestedAndReachesItWithNoImportAtThePress) {
  Fixture fixture;
  fixture.importAhead = ImportReach::kNextChapter;
  // Each chapter has one page. Only the second is imported, and the book was
  // left there. Up would end an import ahead, because it needs the first.
  fixture.EpubBook("book", "/books/book.epub", 4, 5, {1});
  LeaveBookIn(fixture, 1);
  fixture.Start();
  fixture.Settle();
  ASSERT_EQ(fixture.Where(), "chapter 2 at 0+0") << fixture.AllLines();
  // The viewer imports nothing ahead until the page has been shown for
  // kImportAheadAfterUs, and it has no work waiting until then.
  fixture.Wait(BookViewer::kImportAheadAfterUs / 2);
  EXPECT_FALSE(fixture.Said("imports it ahead")) << fixture.AllLines();
  EXPECT_FALSE(fixture.viewer->WorkWaiting());
  EXPECT_TRUE(fixture.viewer->Idle()) << "a future import allows light sleep";
  fixture.clock.now += BookViewer::kImportAheadAfterUs / 2;
  EXPECT_TRUE(fixture.viewer->WorkWaiting());
  EXPECT_FALSE(fixture.viewer->Idle());
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->ChaptersImportedAhead(), 1U) << fixture.AllLines();
  EXPECT_TRUE(fixture.Said("book: chapter 3 has not been imported: the viewer imports it ahead"));
  EXPECT_TRUE(fixture.Said("book: chapter 3 imported in "));
  // With kNextChapter, the viewer imports only the next chapter.
  EXPECT_EQ(fixture.StateOf("book", 2), ChapterState::kWhole);
  EXPECT_EQ(fixture.StateOf("book", 3), ChapterState::kNotImported);
  EXPECT_FALSE(fixture.viewer->ImportingAhead());
  // The viewer keeps the page shown, refreshes nothing, and keeps the memory of
  // its pages.
  EXPECT_EQ(fixture.Where(), "chapter 2 at 0+0");
  EXPECT_EQ(fixture.Refreshes().size(), 1U);
  EXPECT_EQ(fixture.viewer->PagesGivenUp(), 0U);
  EXPECT_EQ(fixture.viewer->MemoryGivenUp(), 0U);
  // Down shows the next chapter's first page without an import after the press.
  fixture.Press(Button::kDown);
  fixture.TickUntilShown();
  EXPECT_EQ(fixture.Where(), "chapter 3 at 0+0");
  EXPECT_EQ(CountSaid(fixture, "book: chapter 3 has not been imported: the viewer imports it"), 0U);
  EXPECT_EQ(fixture.viewer->ChaptersImported(), 1U);
  // The viewer then imports the fourth chapter ahead.
  fixture.Wait(BookViewer::kImportAheadAfterUs);
  EXPECT_EQ(fixture.viewer->ChaptersImportedAhead(), 2U) << fixture.AllLines();
  fixture.Go(Button::kDown);
  EXPECT_EQ(fixture.Where(), "chapter 4 at 0+0");
  // After the book's last chapter, there is nothing to import ahead.
  fixture.Wait(BookViewer::kImportAheadAfterUs);
  EXPECT_EQ(fixture.viewer->ChaptersImported(), 2U);
  EXPECT_FALSE(fixture.Said("could not")) << fixture.AllLines();
  EXPECT_EQ(fixture.storage.OpenCount(), 1);  // The bundle, open for reading.
}

TEST(BookViewer, ImportsTheRestOfTheBookAheadOutwardFromTheChapterShownWithTheEpubOpenedOnce) {
  Fixture fixture;
  fixture.importAhead = ImportReach::kRestOfBook;
  // Each chapter has one page. Only the third is imported, and the book was
  // left there.
  fixture.EpubBook("book", "/books/book.epub", 5, 5, {2});
  LeaveBookIn(fixture, 2);
  fixture.Start();
  fixture.Settle();
  ASSERT_EQ(fixture.Where(), "chapter 3 at 0+0") << fixture.AllLines();
  fixture.Wait(BookViewer::kImportAheadAfterUs);
  EXPECT_EQ(fixture.viewer->ChaptersImportedAhead(), 4U) << fixture.AllLines();
  EXPECT_FALSE(fixture.viewer->ImportingAhead());
  // The viewer imports the chapters after the one shown, and then those before
  // it, each time the nearest first. It opens the EPUB only once.
  std::vector<std::string> imports;
  for (const std::string& line : fixture.LinesThatBegin("book: chapter ")) {
    // Leave out the time of each import, because it differs from run to run.
    if (const std::size_t took = line.find(" imported in "); took != std::string::npos) {
      imports.push_back(line.substr(0, took + 12));
    } else if (line.find(" the viewer imports it ") != std::string::npos) {
      imports.push_back(line);
    }
  }
  EXPECT_EQ(imports, (std::vector<std::string>{
                         "book: chapter 4 has not been imported: the viewer imports it ahead",
                         "book: chapter 4: the viewer imports it from /books/book.epub",
                         "book: chapter 4 imported in",
                         "book: chapter 5 has not been imported: the viewer imports it ahead",
                         "book: chapter 5 imported in",
                         "book: chapter 2 has not been imported: the viewer imports it ahead",
                         "book: chapter 2 imported in",
                         "book: chapter 1 has not been imported: the viewer imports it ahead",
                         "book: chapter 1 imported in",
                     }))
      << fixture.AllLines();
  for (std::size_t chapter = 0; chapter < 5; ++chapter) {
    EXPECT_EQ(fixture.StateOf("book", chapter), ChapterState::kWhole) << "chapter " << chapter + 1;
  }
  EXPECT_EQ(fixture.Where(), "chapter 3 at 0+0");
  EXPECT_EQ(fixture.Refreshes().size(), 1U);
  EXPECT_FALSE(fixture.viewer->WorkWaiting());
  const std::size_t said = fixture.Lines().size();
  fixture.Wait(BookViewer::kImportAheadAfterUs);
  EXPECT_EQ(fixture.Lines().size(), said) << fixture.AllLines();
  // Down and Up reach the other chapters without an import after the press.
  fixture.Go(Button::kDown);
  EXPECT_EQ(fixture.Where(), "chapter 4 at 0+0");
  fixture.Go(Button::kUp);
  fixture.Go(Button::kUp);
  EXPECT_EQ(fixture.Where(), "chapter 2 at 0+0");
  EXPECT_EQ(fixture.viewer->ChaptersImported(), 4U);
  EXPECT_FALSE(fixture.Said("could not")) << fixture.AllLines();
  EXPECT_EQ(fixture.storage.OpenCount(), 1);  // The bundle, open for reading.
}

TEST(BookViewer, ShowsThePageWrittenAheadForDownDuringAnImportAheadWithItsPagesMemoryFreed) {
  // The same presses, with and without an import ahead, show the same pages,
  // and the panel shows the same levels after each press.
  std::array<std::vector<std::string>, 2> where;
  std::array<std::vector<std::vector<std::uint8_t>>, 2> glass;
  for (std::size_t run = 0; run < 2; ++run) {
    Fixture fixture;
    fixture.importAhead = run == 1 ? ImportReach::kRestOfBook : ImportReach::kNothing;
    fixture.drawAhead = true;
    fixture.giveUpMemory = true;
    // The first chapter is imported, and the second is not. The second is so
    // long that the importer writes pages of its segment before it commits the
    // chapter.
    fixture.EpubBook("book", "/books/book.epub", 2, 600, {0});
    const std::size_t made = fixture.storage.Contents(Fixture::BundleOf("book")).size();
    fixture.Start();
    fixture.Settle();
    const auto keep = [&] {
      where[run].push_back(fixture.Where());
      glass[run].push_back(fixture.display.shownLevels);
    };
    keep();
    if (run == 1) {
      RestUntilImportingAhead(fixture);
      ASSERT_TRUE(fixture.viewer->ImportingAhead()) << fixture.AllLines();
      EXPECT_EQ(fixture.viewer->PagesGivenUp(), 1U);
      TickUntilWritten(fixture, "book", made);
      ASSERT_GT(fixture.storage.Contents(Fixture::BundleOf("book")).size(), made);
      ASSERT_TRUE(fixture.viewer->ImportingAhead()) << fixture.AllLines();
    }
    fixture.Go(Button::kDown);
    keep();
    if (run == 1) {
      // The viewer showed the page that it had written ahead, and paused the
      // import until the reader stays on a page.
      EXPECT_TRUE(fixture.Said("book: Down shows the page written ahead, and the import ahead waits"))
          << fixture.AllLines();
      EXPECT_TRUE(fixture.viewer->ImportingAhead());
      fixture.Wait(BookViewer::kImportAheadAfterUs);
      EXPECT_FALSE(fixture.viewer->ImportingAhead());
      EXPECT_EQ(fixture.viewer->ChaptersImportedAhead(), 1U) << fixture.AllLines();
      EXPECT_EQ(fixture.viewer->ImportsAheadAbandoned(), 0U);
      EXPECT_EQ(fixture.StateOf("book", 1), ChapterState::kWhole);
    }
    for (const Button button : {Button::kDown, Button::kRight, Button::kUp, Button::kDown, Button::kDown}) {
      fixture.Go(button);
      keep();
    }
    EXPECT_EQ(fixture.viewer->ChaptersImported(), 1U) << fixture.AllLines();
    EXPECT_FALSE(fixture.Said("could not")) << fixture.AllLines();
    EXPECT_EQ(fixture.storage.OpenCount(), 1);  // The bundle, open for reading.
  }
  ASSERT_EQ(where[0].size(), where[1].size());
  for (std::size_t i = 0; i < where[0].size(); ++i) {
    EXPECT_EQ(where[1][i], where[0][i]) << "after press " << i;
    EXPECT_TRUE(glass[1][i] == glass[0][i]) << "after press " << i << ", at " << where[0][i];
  }
}

// ---- Chapters imported ahead without a wait ----

using Op = bn::test::FakeDisplay::Op;

// Settles the viewer, and expects that this takes less time than the viewer
// waits before an import that a press could end.
void SettleAtOnce(Fixture& fixture) {
  const std::uint64_t from = fixture.clock.now;
  fixture.Settle();
  EXPECT_LT(fixture.clock.now - from, BookViewer::kImportAheadAfterUs / 2) << fixture.AllLines();
}

// Returns whether the viewer has begun an import of chapter `chapter` ahead.
bool BeganAhead(const Fixture& fixture, std::size_t chapter) {
  return CountSaid(fixture, "book: chapter " + std::to_string(chapter + 1) +
                                " has not been imported: the viewer imports it ahead") != 0;
}

TEST(BookViewer, PagesThroughShortChaptersWithoutAnImportAtThePress) {
  for (const bool giveUp : {false, true}) {
    Fixture fixture;
    fixture.importAhead = ImportReach::kNextChapter;
    fixture.drawAhead = true;
    fixture.giveUpMemory = giveUp;
    // Each chapter has one page, and only the first is imported. The viewer
    // does not import the last chapter, so the body class stays undetermined,
    // and the pages that it prepares stay right.
    fixture.EpubBook("book", "/books/book.epub", 6, 5, {0});
    fixture.Start();
    SettleAtOnce(fixture);
    for (std::size_t chapter = 1; chapter < 5; ++chapter) {
      ASSERT_EQ(fixture.StateOf("book", chapter), ChapterState::kWhole) << fixture.AllLines();
      const std::size_t from = fixture.display.calls.size();
      fixture.Press(Button::kDown);
      SettleAtOnce(fixture);
      EXPECT_EQ(fixture.Where(), "chapter " + std::to_string(chapter + 1) + " at 0+0");
      if (chapter < 4) {
        EXPECT_EQ(fixture.display.calls[from].op, Op::kRefresh)
            << "the press drew chapter " << chapter + 1 << ", giveUp " << giveUp;
      }
    }
    EXPECT_EQ(fixture.viewer->ChaptersImportedAhead(), fixture.viewer->ChaptersImported()) << fixture.AllLines();
    EXPECT_EQ(fixture.viewer->ImportsAheadAbandoned(), 0U);
    EXPECT_FALSE(fixture.Said("could not")) << fixture.AllLines();
  }
}

TEST(BookViewer, PreparesTheNextChaptersFirstPageBeforeItImportsTheChapterAfterIt) {
  for (const bool giveUp : {false, true}) {
    Fixture fixture;
    fixture.importAhead = ImportReach::kRestOfBook;
    fixture.drawAhead = true;
    fixture.giveUpMemory = giveUp;
    fixture.EpubBook("book", "/books/book.epub", 4, 5, {0});
    fixture.Start();
    fixture.TickUntilShown();
    const std::size_t written = fixture.display.Count(Op::kWrite);
    for (int turn = 0; turn < 100000 && !BeganAhead(fixture, 2) &&
                       (turn < 100 || fixture.viewer->WorkWaiting() || fixture.display.busy);
         ++turn) {
      fixture.display.busy = false;
      fixture.viewer->Tick();
    }
    EXPECT_TRUE(fixture.Said("book: chapter 2 imported in ")) << fixture.AllLines();
    EXPECT_GT(fixture.display.Count(Op::kWrite), written) << "giveUp " << giveUp << "\n" << fixture.AllLines();
    // Without PSRAM, the next press could end the import of the third chapter,
    // so that import waits.
    EXPECT_EQ(BeganAhead(fixture, 2), !giveUp) << fixture.AllLines();
    fixture.Wait(BookViewer::kImportAheadAfterUs);
    EXPECT_EQ(fixture.StateOf("book", 3), ChapterState::kWhole) << fixture.AllLines();
    // With PSRAM, the run goes on, so the importer opens the EPUB only once.
    EXPECT_EQ(fixture.LinesThatBegin("book: chapter 2: the viewer imports it from ").size(), 1U);
    EXPECT_EQ(fixture.LinesThatBegin("book: chapter 3: the viewer imports it from ").size(), giveUp ? 1U : 0U);
  }
}

TEST(BookViewer, FinishesTheImportOfTheNextChapterWithoutAWaitOnceTheKeptPageEndsTheChapter) {
  // The chapter shown has two pages. The reader stays on the first, so the
  // viewer begins to import the second chapter with the memory of its pages.
  // Down then shows the kept page, which is the last of the chapter.
  Fixture fixture;
  fixture.importAhead = ImportReach::kRestOfBook;
  fixture.drawAhead = true;
  fixture.giveUpMemory = true;
  fixture.EpubBook("book", "/books/book.epub", 3, 10, {0});
  fixture.Start();
  fixture.Settle();
  EXPECT_FALSE(BeganAhead(fixture, 1)) << fixture.AllLines();
  RestUntilImportingAhead(fixture);
  TickSlowly(fixture, 5);
  ASSERT_TRUE(fixture.viewer->ImportingAhead()) << fixture.AllLines();
  fixture.Press(Button::kDown);
  fixture.TickUntilShown();
  ASSERT_EQ(fixture.Where(), "chapter 1 at 5+0") << fixture.AllLines();
  ASSERT_TRUE(fixture.viewer->ImportingAhead()) << fixture.AllLines();
  SettleAtOnce(fixture);
  EXPECT_FALSE(fixture.viewer->ImportingAhead()) << "the run keeps the memory of the pages";
  EXPECT_EQ(fixture.viewer->ImportsAheadAbandoned(), 0U);
  EXPECT_EQ(fixture.StateOf("book", 1), ChapterState::kWhole);
  EXPECT_FALSE(BeganAhead(fixture, 2)) << fixture.AllLines();
  const std::size_t from = fixture.display.calls.size();
  fixture.Press(Button::kDown);
  fixture.TickUntilShown();
  EXPECT_EQ(fixture.Where(), "chapter 2 at 0+0");
  EXPECT_EQ(fixture.display.calls[from].op, Op::kRefresh) << fixture.AllLines();
}

TEST(BookViewer, WaitsToImportAfterTheImportOfTheNextChapterHasFailed) {
  for (const bool giveUp : {false, true}) {
    Fixture fixture;
    fixture.importAhead = ImportReach::kRestOfBook;
    fixture.drawAhead = true;
    fixture.giveUpMemory = giveUp;
    fixture.EpubBook("book", "/books/book.epub", 3, 5, {0});
    fixture.Start();
    fixture.TickUntilShown();
    // The viewer saves nothing yet, so the next write is the importer's. The
    // card fails it.
    fixture.storage.failWriteAfter = 0;
    SettleAtOnce(fixture);
    ASSERT_EQ(fixture.storage.writesFailed, 1);
    ASSERT_TRUE(fixture.Said("book: chapter 2: the viewer could not import it (")) << fixture.AllLines();
    // Down would try the second chapter again, and end an import of the third.
    EXPECT_FALSE(BeganAhead(fixture, 2)) << "giveUp " << giveUp << "\n" << fixture.AllLines();
    EXPECT_FALSE(fixture.viewer->WorkWaiting());
    fixture.Wait(BookViewer::kImportAheadAfterUs);
    EXPECT_EQ(fixture.StateOf("book", 1), ChapterState::kNotImported);
    EXPECT_EQ(fixture.StateOf("book", 2), ChapterState::kWhole) << "giveUp " << giveUp << "\n" << fixture.AllLines();
  }
}

TEST(BookViewer, ImportsWithoutAWaitWithPsramUnlessUpReachesAChapterThatIsNotImported) {
  for (const bool previousImported : {false, true}) {
    Fixture fixture;
    fixture.importAhead = ImportReach::kRestOfBook;
    fixture.drawAhead = true;
    // The reader left the book on the first of the third chapter's two pages.
    fixture.EpubBook("book", "/books/book.epub", 4, 10,
                     previousImported ? std::vector<std::size_t>{1, 2} : std::vector<std::size_t>{2});
    LeaveBookIn(fixture, 2);
    fixture.Start();
    SettleAtOnce(fixture);
    ASSERT_EQ(fixture.Where(), "chapter 3 at 0+0") << fixture.AllLines();
    EXPECT_EQ(BeganAhead(fixture, 3), previousImported) << fixture.AllLines();
    EXPECT_FALSE(fixture.viewer->WorkWaiting());
    fixture.Wait(BookViewer::kImportAheadAfterUs);
    EXPECT_EQ(fixture.viewer->ChaptersImportedAhead(), previousImported ? 2U : 3U) << fixture.AllLines();
  }
}

TEST(BookViewer, ImportsTheNextChapterOnlyOnceThePanelHasShownTheGraysOfThePage) {
  for (const bool giveUp : {false, true}) {
    Fixture fixture;
    fixture.importAhead = ImportReach::kRestOfBook;
    fixture.drawAhead = true;
    fixture.giveUpMemory = giveUp;
    // The letters "yy" have two thirds of full ink, so each page has a gray
    // pass.
    fixture.storage.Put("/books/book.epub", bn::test::Epub(bn::test::BookOfChapters(2, 5, "yy")));
    fixture.EpubBook("book", "/books/book.epub", 2, 5, {0});
    fixture.Start();
    fixture.TickUntilRefreshing();
    ASSERT_EQ(fixture.display.Count(Op::kRefresh), 1U);
    fixture.TickWhileBusy();
    EXPECT_FALSE(BeganAhead(fixture, 1)) << fixture.AllLines();
    fixture.display.busy = false;
    for (int turn = 0; turn < 1000 && fixture.display.Count(Op::kGrayRefresh) == 0; ++turn) {
      fixture.switcher->Tick();
      EXPECT_FALSE(BeganAhead(fixture, 1)) << fixture.AllLines();
    }
    ASSERT_EQ(fixture.display.Count(Op::kGrayRefresh), 1U);
    fixture.TickWhileBusy();
    EXPECT_FALSE(BeganAhead(fixture, 1)) << fixture.AllLines();
    SettleAtOnce(fixture);
    EXPECT_TRUE(fixture.viewer->GrayShown());
    EXPECT_EQ(fixture.StateOf("book", 1), ChapterState::kWhole) << fixture.AllLines();
  }
}

TEST(BookViewer, ShowsThePageBeforeForUpDuringTheImportOfTheNextChapter) {
  for (const bool giveUp : {false, true}) {
    Fixture fixture;
    fixture.importAhead = ImportReach::kRestOfBook;
    fixture.drawAhead = true;
    fixture.giveUpMemory = giveUp;
    // The first chapter has two pages.
    WithALongSecondChapter(fixture, 10);
    fixture.Start();
    fixture.TickUntilShown();
    fixture.Press(Button::kDown);
    fixture.TickUntilShown();
    ASSERT_EQ(fixture.Where(), "chapter 1 at 5+0") << fixture.AllLines();
    TickUntilImportingAhead(fixture);
    TickSlowly(fixture, 5);
    ASSERT_TRUE(fixture.viewer->ImportingAhead()) << fixture.AllLines();
    fixture.Press(Button::kUp);
    fixture.TickUntilShown();
    EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0") << fixture.AllLines();
    EXPECT_EQ(fixture.viewer->ImportsAheadAbandoned(), giveUp ? 1U : 0U);
    // The page does not end the chapter, so without PSRAM the next import
    // waits.
    fixture.Settle();
    EXPECT_EQ(fixture.StateOf("book", 1), giveUp ? ChapterState::kNotImported : ChapterState::kWhole);
  }
}

// ---- The start of a long chapter ----

// Puts an EPUB on the card whose chapters are so long that, while the reader
// waits for one, the viewer imports only its start. Makes its bundle, with the
// chapters in `imported`.
void LongChapters(Fixture& fixture, std::size_t chapters, const std::vector<std::size_t>& imported = {}) {
  constexpr std::size_t kParagraphs = 4000;
  fixture.storage.Put("/books/book.epub",
                      bn::test::Epub(bn::test::BookOfChapters(chapters, kParagraphs, "xx xx xx xx")));
  fixture.EpubBook("book", "/books/book.epub", chapters, kParagraphs, imported);
}

TEST(BookViewer, ShowsTheSamePagesFromAChaptersStartAsFromAllOfIt) {
  // The same presses in a book that is fully imported, in one whose chapters
  // the viewer imports only after a press, and in one whose chapters it also
  // imports ahead. Each runs with and without freeing the memory of the pages
  // for an import.
  std::vector<std::string> where;
  std::vector<std::vector<std::uint8_t>> glass;
  for (const auto reach : {std::optional<ImportReach>(), std::optional(ImportReach::kNothing),
                           std::optional(ImportReach::kNextChapter), std::optional(ImportReach::kRestOfBook)}) {
    for (const bool giveUp : {false, true}) {
      SCOPED_TRACE(std::to_string(reach ? static_cast<int>(*reach) : -1) + (giveUp ? " with memory freed" : ""));
      Fixture fixture;
      fixture.drawAhead = true;
      fixture.giveUpMemory = giveUp;
      fixture.importAhead = reach.value_or(ImportReach::kNothing);
      LongChapters(fixture, 3, reach ? std::vector<std::size_t>{} : std::vector<std::size_t>{0, 1, 2});
      fixture.Start();
      fixture.Settle();
      EXPECT_EQ(fixture.StateOf("book", 0),
                reach == ImportReach::kNothing ? ChapterState::kStarted : ChapterState::kWhole);
      std::vector<std::string> places{fixture.Where()};
      std::vector<std::vector<std::uint8_t>> shown{fixture.display.shownLevels};
      for (const Button button : {Button::kDown, Button::kDown, Button::kUp, Button::kRight, Button::kDown, Button::kUp,
                                  Button::kUp, Button::kDown, Button::kRight, Button::kLeft}) {
        fixture.Go(button);
        places.push_back(fixture.Where());
        shown.push_back(fixture.display.shownLevels);
      }
      EXPECT_FALSE(fixture.Said("could not")) << fixture.AllLines();
      EXPECT_EQ(fixture.storage.OpenCount(), 1);  // The bundle, open for reading.
      if (where.empty()) {
        where = places;
        glass = shown;
        continue;
      }
      EXPECT_EQ(places, where);
      for (std::size_t i = 0; i < glass.size(); ++i) {
        EXPECT_TRUE(shown[i] == glass[i]) << "after press " << i << ", at " << places[i];
      }
    }
  }
}

TEST(BookViewer, ImportsTheRestOfTheChapterShownAtOnceAndTheOthersAfterARest) {
  Fixture fixture;
  fixture.importAhead = ImportReach::kRestOfBook;
  fixture.drawAhead = true;
  fixture.giveUpMemory = true;
  LongChapters(fixture, 2);
  fixture.Start();
  fixture.Settle();
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0") << fixture.AllLines();
  EXPECT_TRUE(fixture.Said("book: chapter 1: its start imported in "));
  EXPECT_TRUE(fixture.Said("book: chapter 1 imported in "));
  EXPECT_EQ(fixture.StateOf("book", 0), ChapterState::kWhole);
  EXPECT_EQ(fixture.StateOf("book", 1), ChapterState::kNotImported);
  EXPECT_EQ(fixture.Refreshes().size(), 1U);
  EXPECT_EQ(fixture.viewer->ChaptersImported(), 1U);
  // Ahead, the viewer imports the whole chapter, and not only its start.
  fixture.Wait(BookViewer::kImportAheadAfterUs);
  EXPECT_EQ(fixture.StateOf("book", 1), ChapterState::kWhole);
  EXPECT_EQ(fixture.LinesThatBegin("book: chapter 2: its start").size(), 0U);
}

TEST(BookViewer, GoesOnWithTheRestOfTheChapterShownForDownPastThePageItKept) {
  Fixture fixture;
  fixture.importAhead = ImportReach::kRestOfBook;
  fixture.drawAhead = true;
  fixture.giveUpMemory = true;
  LongChapters(fixture, 2);
  const std::size_t made = fixture.storage.Contents(Fixture::BundleOf("book")).size();
  fixture.Start();
  fixture.TickUntilShown();
  for (int turn = 0; turn < 100000 && !fixture.viewer->ImportingAhead(); ++turn) {
    fixture.display.busy = false;
    fixture.viewer->Tick();
  }
  ASSERT_EQ(fixture.StateOf("book", 0), ChapterState::kStarted);
  TickUntilWritten(fixture, "book", made);
  TickSlowly(fixture, 5);
  ASSERT_TRUE(fixture.viewer->ImportingAhead()) << fixture.AllLines();
  // The first Down shows the page that the viewer wrote ahead. The second needs
  // the rest of the chapter.
  fixture.Press(Button::kDown);
  fixture.Press(Button::kDown);
  fixture.Settle();
  EXPECT_EQ(fixture.Where(), "chapter 1 at 10+0") << fixture.AllLines();
  EXPECT_TRUE(fixture.Said("book: Down shows the page written ahead, and the import ahead waits"))
      << fixture.AllLines();
  EXPECT_TRUE(fixture.Said("book: chapter 1: the viewer goes on with its import ahead")) << fixture.AllLines();
  EXPECT_EQ(fixture.viewer->ImportsAheadAbandoned(), 0U);
  EXPECT_EQ(fixture.StateOf("book", 0), ChapterState::kWhole);
  EXPECT_FALSE(fixture.Said("could not")) << fixture.AllLines();
}

TEST(BookViewer, NeedsOnlyTheStartOfAChapterThatItWasImportingAheadWhenThePressComes) {
  for (const bool giveUp : {false, true}) {
    Fixture fixture;
    fixture.importAhead = ImportReach::kRestOfBook;
    fixture.drawAhead = true;
    fixture.giveUpMemory = giveUp;
    WithALongSecondChapter(fixture, 5);
    fixture.Start();
    fixture.TickUntilShown();
    TickUntilImportingAhead(fixture);
    TickSlowly(fixture, 5);
    ASSERT_TRUE(fixture.viewer->ImportingAhead()) << fixture.AllLines();
    fixture.Press(Button::kDown);
    fixture.TickUntilShown();
    EXPECT_EQ(fixture.Where(), "chapter 2 at 0+0") << fixture.AllLines();
    EXPECT_EQ(fixture.StateOf("book", 1), ChapterState::kStarted) << fixture.AllLines();
    fixture.Settle();
    EXPECT_EQ(fixture.StateOf("book", 1), ChapterState::kWhole);
    EXPECT_EQ(fixture.Where(), "chapter 2 at 0+0");
    EXPECT_FALSE(fixture.Said("could not")) << fixture.AllLines();
  }
}

TEST(BookViewer, OpensABookAgainWhereOnlyTheStartOfItsChapterWasImported) {
  Fixture fixture;
  LongChapters(fixture, 2);
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kDown);
  const std::string left = fixture.Where();
  ASSERT_EQ(fixture.StateOf("book", 0), ChapterState::kStarted);
  fixture.Wait(BookViewer::kSaveAfterUs);
  fixture.StartAgain();
  EXPECT_EQ(fixture.Where(), left);
  EXPECT_EQ(fixture.StateOf("book", 0), ChapterState::kStarted);
  EXPECT_FALSE(fixture.Said("has not been imported")) << fixture.AllLines();
  EXPECT_FALSE(fixture.Said("could not")) << fixture.AllLines();
}

TEST(BookViewer, EstimatesTheTimeLeftInAChapterOnlyOnceItHasImportedAllOfIt) {
  for (const auto reach : {ImportReach::kNothing, ImportReach::kNextChapter}) {
    Fixture fixture;
    fixture.importAhead = reach;
    LongChapters(fixture, 2);
    fixture.Start();
    fixture.Settle();
    // With kNextChapter, the viewer has imported the rest of the chapter by
    // this point. Turn the page, because the viewer drew the first page before
    // that.
    fixture.Go(Button::kDown);
    const bool started = reach == ImportReach::kNothing;
    ASSERT_EQ(fixture.StateOf("book", 0), started ? ChapterState::kStarted : ChapterState::kWhole);
    ASSERT_TRUE(fixture.Choose({"Reading statistics"}, true)) << fixture.AllLines();
    ASSERT_EQ(fixture.viewer->ShownMenuLabel(6), "Chapter");
    EXPECT_EQ(fixture.viewer->ShownMenuText(6).value == "Unavailable", started)
        << fixture.viewer->ShownMenuText(6).value;
  }
}

TEST(BookViewer, FreesTheImporterBeforeTheNextChapterOnceDownHasShownThePageWrittenAhead) {
  Fixture fixture;
  fixture.importAhead = ImportReach::kRestOfBook;
  fixture.drawAhead = true;
  fixture.giveUpMemory = true;
  // Each chapter fills several pages of its segment before the importer commits
  // it. Chapter 1 has enough text to determine the body class, so that the
  // later imports do not change the layout of the page drawn ahead.
  fixture.storage.Put("/books/book.epub", bn::test::Epub(bn::test::BookOfChapters(3, 600, "xx xx xx xx")));
  fixture.EpubBook("book", "/books/book.epub", 3, 600, {0});
  const std::size_t made = fixture.storage.Contents(Fixture::BundleOf("book")).size();
  fixture.Start();
  fixture.Settle();
  RestUntilImportingAhead(fixture);
  TickUntilWritten(fixture, "book", made);
  ASSERT_TRUE(fixture.viewer->ImportingAhead()) << fixture.AllLines();
  fixture.Go(Button::kDown);
  ASSERT_TRUE(fixture.Said("book: Down shows the page written ahead, and the import ahead waits"))
      << fixture.AllLines();
  // The next time the reader stays on a page, the viewer finishes the import of
  // chapter 2. It then frees the importer, allocates the memory of its pages,
  // and prepares the pages around the page shown. After that, it frees the
  // memory again and imports chapter 3.
  fixture.Wait(BookViewer::kImportAheadAfterUs);
  EXPECT_EQ(fixture.viewer->ChaptersImportedAhead(), 2U) << fixture.AllLines();
  EXPECT_EQ(fixture.viewer->PagesGivenUp(), 2U);
  EXPECT_EQ(fixture.LinesThatBegin("book: chapter 2: the viewer imports it from ").size(), 1U);
  EXPECT_EQ(fixture.LinesThatBegin("book: chapter 3: the viewer imports it from ").size(), 1U);
  EXPECT_EQ(fixture.StateOf("book", 1), ChapterState::kWhole);
  EXPECT_EQ(fixture.StateOf("book", 2), ChapterState::kWhole);
  // After all the imports, the viewer has the memory of its pages again. Down
  // shows a page that it laid out and drew ahead.
  EXPECT_FALSE(fixture.viewer->ImportingAhead());
  ASSERT_EQ(fixture.Where(), "chapter 1 at 5+0");
  fixture.Go(Button::kDown);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 10+0");
  const std::string page = fixture.LinesThatBegin("book: chapter 1 at 10+0").back();
  EXPECT_NE(page.find("(laid out ahead in "), std::string::npos) << page;
  EXPECT_NE(page.find("(drawn ahead in "), std::string::npos) << page;
  EXPECT_FALSE(fixture.Said("could not")) << fixture.AllLines();
}

// Lets the viewer finish the import ahead, and then runs the loop until it
// settles. Each reading of the clock advances it by 5 ms, as long as a turn of
// work ahead may take. So the finder needs several turns to open the chapter
// shown again, as on a device.
void ReopenTheChapterSlowly(Fixture& fixture) {
  for (int turn = 0; turn < 100000 && fixture.viewer->ImportingAhead(); ++turn) {
    fixture.display.busy = false;
    fixture.viewer->Tick();
  }
  ASSERT_FALSE(fixture.viewer->ImportingAhead()) << fixture.AllLines();
  fixture.clock.step = 5000;
  fixture.Settle();
  fixture.clock.step = SteppingClock{}.step;
}

TEST(BookViewer, KeepsThePagesAroundThePageShownReadyWhereOpeningItsChapterAgainTakesSeveralTurns) {
  // Without PSRAM, Down and Up still show a page that the viewer laid out
  // ahead, after an import ahead.
  for (const Button button : {Button::kDown, Button::kUp}) {
    Fixture fixture;
    // The viewer does not import the third chapter, so the book's body class
    // stays undetermined and the viewer does not lay out its pages again.
    fixture.importAhead = ImportReach::kNextChapter;
    fixture.drawAhead = true;
    fixture.giveUpMemory = true;
    fixture.pageChrome = true;
    fixture.EpubBook("book", "/books/book.epub", 3, 40, {0});
    fixture.Start();
    fixture.Settle();
    fixture.Go(Button::kDown);
    const std::size_t shown = fixture.viewer->First().block;
    ASSERT_GT(shown, 0U);
    RestUntilImportingAhead(fixture);
    ASSERT_TRUE(fixture.viewer->ImportingAhead()) << fixture.AllLines();
    ReopenTheChapterSlowly(fixture);
    ASSERT_EQ(fixture.viewer->ChaptersImportedAhead(), 1U) << fixture.AllLines();
    ASSERT_EQ(fixture.viewer->PagesGivenUp(), 1U);
    fixture.Go(button);
    EXPECT_EQ(fixture.Where(), "chapter 1 at " + std::to_string(button == Button::kDown ? 2 * shown : 0) + "+0");
    const std::string page = fixture.LinesThatBegin("book: " + fixture.Where()).back();
    EXPECT_NE(page.find(" (laid out ahead in "), std::string::npos) << page;
    EXPECT_FALSE(fixture.Said("could not")) << fixture.AllLines();
  }
}

// Returns an image of TestFaces() with the monospace face in all four styles.
// The smaller serif, which the lines above and below a page use, has digits.
// Each digit is a pixel wider than the previous one, so that the pixels show
// the number.
std::vector<std::uint8_t> ImageWithFourMonospaceStyles() {
  std::vector<bn::test::ImageFace> faces = bn::test::viewer::TestFaces();
  for (const std::uint16_t size : {std::uint16_t{20}, std::uint16_t{30}}) {
    for (std::uint8_t style = 1; style < 4; ++style) {
      faces.push_back(bn::test::viewer::TestFace(bn::test::viewer::kMono, style, size));
    }
  }
  for (std::uint32_t digit = '0'; digit <= '9'; ++digit) {
    faces.front().glyphs[digit] = bn::test::Block(40, static_cast<std::uint8_t>(digit - '0' + 1), 10, 3);
  }
  return bn::test::FontImageBytes(faces);
}

// Returns a block that begins a new page, in four styles of the face that
// `family` names.
bn::test::BookBlock PageInFourStyles(bn::epub::CssFamilyClass family) {
  bn::test::BookBlock block;
  block.style.has = bn::epub::kBlockBreaking;
  block.style.breaking = bn::epub::kBreakPageBefore;
  for (std::uint16_t bits = 0; bits < 4; ++bits) {
    block.pieces.push_back(bn::test::BookStyle(bn::test::viewer::RunOf(bits, family)));
    block.pieces.push_back(bn::test::BookText("x "));
  }
  return block;
}

TEST(BookViewer, KeepsTheChromeOfThePageWrittenAheadWhereThePagesAroundItNeedMoreFacesThanItKeeps) {
  // The page shown uses the serif in four styles. The pages before and after it
  // use the monospace face in four styles, and the lines above and below a page
  // use a smaller serif. The panel must show the same after each press, whether
  // the finder needs one turn or several to open the chapter again after the
  // import ahead.
  using bn::epub::CssFamilyClass;
  std::array<std::vector<std::vector<std::uint8_t>>, 2> glass;
  for (std::size_t run = 0; run < 2; ++run) {
    Fixture fixture;
    fixture.importAhead = ImportReach::kNextChapter;
    fixture.drawAhead = true;
    fixture.giveUpMemory = true;
    fixture.pageChrome = true;
    fixture.image = ImageWithFourMonospaceStyles();
    fixture.storage.Put(Fixture::EpubOf("book"), bn::test::Epub(bn::test::BookOfChapters(3, 5)));
    const bn::test::BookChapter chapter = {
        .imported = true,
        .blocks = {bn::test::BookParagraph("xx"), PageInFourStyles(CssFamilyClass::kMono),
                   PageInFourStyles(CssFamilyClass::kUnset), PageInFourStyles(CssFamilyClass::kMono),
                   PageInFourStyles(CssFamilyClass::kUnset)}};
    const bn::test::BookChapter missing = {.imported = false, .blocks = {}};
    // The title uses y, the letter that the test images draw in gray.
    fixture.Book("book", {chapter, missing, missing}, 700, {}, {}, {.title = "yy", .contents = {}});
    fixture.Start();
    fixture.Settle();
    fixture.Go(Button::kDown);
    fixture.Go(Button::kDown);
    ASSERT_EQ(fixture.Where(), "chapter 1 at 2+0") << fixture.AllLines();
    RestUntilImportingAhead(fixture);
    ASSERT_TRUE(fixture.viewer->ImportingAhead()) << fixture.AllLines();
    if (run == 1) {
      ReopenTheChapterSlowly(fixture);
    } else {
      fixture.Settle();
    }
    ASSERT_EQ(fixture.viewer->ChaptersImportedAhead(), 1U) << fixture.AllLines();
    for (const std::string where : {"chapter 1 at 3+0", "chapter 1 at 4+0"}) {
      fixture.Press(Button::kDown);
      fixture.TickUntilShown();
      ASSERT_EQ(fixture.Where(), where) << fixture.AllLines();
      const std::string page = fixture.LinesThatBegin("book: " + where).back();
      EXPECT_NE(page.find(" (drawn ahead in "), std::string::npos) << page;
      glass[run].push_back(fixture.display.shownLevels);
      // The title's first letter, above the page's text, is gray.
      const auto glyphs = fixture.viewer->Glyphs();
      const auto title = std::ranges::min_element(glyphs, {}, &BookViewer::Placed::y);
      ASSERT_NE(title, glyphs.end());
      EXPECT_EQ(int{fixture.display.LevelAt(static_cast<std::size_t>(title->x), static_cast<std::size_t>(title->y))}, 1)
          << "run " << run << ", " << where;
      fixture.Settle();
    }
  }
  // The lines above and below the page are equally dark in both runs, and no
  // trace of the previous page number is left.
  EXPECT_TRUE(glass[1][0] == glass[0][0]);
  EXPECT_TRUE(glass[1][1] == glass[0][1]);
}

TEST(BookViewer, AbandonsAnImportAheadForUpWithItsPagesMemoryFreedAndBeginsItAgainAtTheNextRest) {
  Fixture fixture;
  fixture.importAhead = ImportReach::kRestOfBook;
  fixture.drawAhead = true;
  fixture.giveUpMemory = true;
  fixture.EpubBook("book", "/books/book.epub", 2, 12, {0});
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kDown);
  ASSERT_EQ(fixture.Where(), "chapter 1 at 5+0");
  RestUntilImportingAhead(fixture);
  TickSlowly(fixture, 5);
  ASSERT_TRUE(fixture.viewer->ImportingAhead()) << fixture.AllLines();
  fixture.Go(Button::kUp);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
  EXPECT_TRUE(fixture.Said("book: chapter 2: a press abandons its import ahead")) << fixture.AllLines();
  EXPECT_FALSE(fixture.viewer->ImportingAhead());
  EXPECT_EQ(fixture.viewer->ImportsAheadAbandoned(), 1U);
  EXPECT_EQ(fixture.viewer->ChaptersImportedAhead(), 0U);
  EXPECT_EQ(fixture.StateOf("book", 1), ChapterState::kNotImported);
  EXPECT_EQ(fixture.storage.OpenCount(), 1);  // The bundle, open for reading.
  // The next time the reader stays on the page, the viewer imports the chapter
  // again from its beginning.
  fixture.Wait(BookViewer::kImportAheadAfterUs);
  EXPECT_EQ(fixture.viewer->ChaptersImportedAhead(), 1U) << fixture.AllLines();
  EXPECT_EQ(fixture.StateOf("book", 1), ChapterState::kWhole);
  fixture.Go(Button::kRight);
  EXPECT_EQ(fixture.Where(), "chapter 2 at 0+0");
  EXPECT_EQ(fixture.viewer->ChaptersImported(), 1U);
  EXPECT_FALSE(fixture.Said("could not")) << fixture.AllLines();
}

TEST(BookViewer, ASecondDownUsesTheImportOnlyWhenThePreparedPageEndedTheChapter) {
  for (const bool last : {false, true}) {
    Fixture fixture;
    fixture.importAhead = ImportReach::kRestOfBook;
    fixture.drawAhead = true;
    fixture.giveUpMemory = true;
    // Each page has five lines. The prepared page is the second.
    fixture.EpubBook("book", "/books/book.epub", 2, last ? 10 : 17, {0});
    fixture.Start();
    fixture.Settle();
    RestUntilImportingAhead(fixture);
    TickSlowly(fixture, 5);
    ASSERT_TRUE(fixture.viewer->ImportingAhead());
    fixture.Press(Button::kDown);
    fixture.TickUntilShown();
    ASSERT_EQ(fixture.Where(), "chapter 1 at 5+0") << fixture.AllLines();
    ASSERT_TRUE(fixture.viewer->ImportingAhead()) << fixture.AllLines();

    // Down comes before the viewer continues the import. No other page is
    // prepared.
    fixture.Go(Button::kDown);
    const std::string expected = last ? "chapter 2 at 0+0" : "chapter 1 at 10+0";
    EXPECT_EQ(fixture.Where(), expected) << fixture.AllLines();
    EXPECT_FALSE(fixture.viewer->ImportingAhead());
    EXPECT_EQ(fixture.viewer->ImportsAheadAbandoned(), last ? 0U : 1U);
    EXPECT_EQ(fixture.viewer->ChaptersImported(), last ? 1U : 0U);
    EXPECT_EQ(fixture.StateOf("book", 1), last ? ChapterState::kWhole : ChapterState::kNotImported);
    EXPECT_EQ(fixture.storage.OpenCount(), 1);
    fixture.Wait(BookViewer::kSaveAfterUs + 1000);
    fixture.StartAgain();
    EXPECT_EQ(fixture.Where(), expected) << fixture.AllLines();
  }
}

TEST(BookViewer, ShowsTheNextChaptersFirstPageWrittenAheadForDownDuringTheImportOfAnother) {
  Fixture fixture;
  fixture.importAhead = ImportReach::kRestOfBook;
  fixture.drawAhead = true;
  fixture.giveUpMemory = true;
  // The first two chapters are imported, and have two pages each. The third is
  // not imported.
  fixture.EpubBook("book", "/books/book.epub", 3, 10, {0, 1});
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kDown);
  ASSERT_EQ(fixture.Where(), "chapter 1 at 5+0");
  RestUntilImportingAhead(fixture);
  TickSlowly(fixture, 5);
  ASSERT_TRUE(fixture.viewer->ImportingAhead()) << fixture.AllLines();
  fixture.Go(Button::kDown);
  EXPECT_TRUE(fixture.Said("book: Down shows the page written ahead, and the import ahead waits"))
      << fixture.AllLines();
  EXPECT_EQ(fixture.Where(), "chapter 2 at 0+0");
  EXPECT_TRUE(fixture.viewer->ImportingAhead());
  EXPECT_EQ(fixture.viewer->ImportsAheadAbandoned(), 0U);

  // The next time the reader stays on a page, the viewer finishes the import,
  // and then prepares the pages around the page shown.
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  EXPECT_EQ(fixture.LeftAt("book"), "chapter 2 at 0+0");
  fixture.Wait(BookViewer::kImportAheadAfterUs);
  EXPECT_FALSE(fixture.viewer->ImportingAhead());
  EXPECT_EQ(fixture.StateOf("book", 2), ChapterState::kWhole);
  EXPECT_EQ(fixture.viewer->ChaptersImportedAhead(), 1U);
  // Now that every chapter is imported, the viewer knows the book's body class.
  // It lays out the next page again after the press.
  fixture.Go(Button::kDown);
  EXPECT_EQ(fixture.Where(), "chapter 2 at 5+0");
  const std::size_t from = fixture.display.calls.size();
  fixture.Go(Button::kDown);
  EXPECT_EQ(fixture.Where(), "chapter 3 at 0+0");
  EXPECT_EQ(fixture.display.calls[from].op, bn::test::FakeDisplay::Op::kRefresh);
  for (const char* where : {"chapter 2 at 5+0", "chapter 2 at 0+0", "chapter 1 at 5+0", "chapter 1 at 0+0"}) {
    fixture.Go(Button::kUp);
    EXPECT_EQ(fixture.Where(), where);
  }
  EXPECT_FALSE(fixture.Said("could not")) << fixture.AllLines();
}

TEST(BookViewer, KeepsTheNextChaptersFirstPageThroughAnImportAheadThatFitsBesideItsMemory) {
  Fixture fixture;
  fixture.drawAhead = true;
  // Each chapter has one page.
  fixture.EpubBook("book", "/books/book.epub", 4, 5, {0, 1});
  fixture.Start();
  fixture.Settle();
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  // The next chapter's first page is in the spare plane. The card makes the
  // third chapter's import fail, so that the body class stays undetermined, and
  // the page in the spare plane is still right after the import ahead.
  const std::size_t written = fixture.display.Count(Op::kWrite);
  fixture.storage.failWriteAfter = 0;
  BeginImportingAhead(fixture);
  fixture.Settle();
  ASSERT_EQ(fixture.StateOf("book", 2), ChapterState::kNotImported);
  ASSERT_EQ(fixture.viewer->ChaptersImportedAhead(), 1U) << fixture.AllLines();
  ASSERT_FALSE(fixture.viewer->ImportingAhead());
  EXPECT_EQ(fixture.display.Count(Op::kWrite), written) << "the viewer prepared the page again";
  const std::size_t from = fixture.display.calls.size();
  fixture.Go(Button::kDown);
  EXPECT_EQ(fixture.Where(), "chapter 2 at 0+0");
  EXPECT_EQ(fixture.display.calls[from].op, Op::kRefresh);
}

TEST(BookViewer, PreparesTheFirstPageOfAChapterThatItHasImportedAhead) {
  for (const bool giveUp : {false, true}) {
    Fixture fixture;
    fixture.importAhead = ImportReach::kNextChapter;
    fixture.drawAhead = true;
    fixture.giveUpMemory = giveUp;
    // Each chapter has one page, and the viewer imports the next chapter while
    // it shows a page. It never imports the last chapter, so the body class
    // stays undetermined.
    fixture.EpubBook("book", "/books/book.epub", 4, 5, {0});
    fixture.Start();
    fixture.Settle();
    for (const char* where : {"chapter 2 at 0+0", "chapter 3 at 0+0"}) {
      fixture.Wait(BookViewer::kImportAheadAfterUs);
      const std::size_t from = fixture.display.calls.size();
      fixture.Go(Button::kDown);
      EXPECT_EQ(fixture.Where(), where);
      EXPECT_EQ(fixture.display.calls[from].op, bn::test::FakeDisplay::Op::kRefresh)
          << where << " " << giveUp << fixture.AllLines();
    }
    EXPECT_FALSE(fixture.Said("could not")) << fixture.AllLines();
  }
}

TEST(BookViewer, GoesOnWithAnImportAheadForDownFromTheChaptersLastPage) {
  for (const bool giveUp : {false, true}) {
    Fixture fixture;
    fixture.importAhead = ImportReach::kRestOfBook;
    fixture.drawAhead = true;
    fixture.giveUpMemory = giveUp;
    // Each chapter has one page.
    fixture.EpubBook("book", "/books/book.epub", 2, 5, {0});
    fixture.Start();
    fixture.TickUntilShown();
    ASSERT_EQ(fixture.Where(), "chapter 1 at 0+0");
    TickUntilImportingAhead(fixture);
    TickSlowly(fixture, 5);
    ASSERT_TRUE(fixture.viewer->ImportingAhead()) << fixture.AllLines();
    fixture.Go(Button::kDown);
    // The reader waits only for the rest of the import.
    EXPECT_EQ(fixture.Where(), "chapter 2 at 0+0") << fixture.AllLines();
    EXPECT_TRUE(fixture.Said("book: chapter 2: the viewer goes on with its import ahead")) << fixture.AllLines();
    EXPECT_TRUE(fixture.Said("book: chapter 2 imported in ")) << fixture.AllLines();
    EXPECT_EQ(fixture.LinesThatBegin("book: chapter 2 has not been imported").size(), 1U);
    EXPECT_EQ(fixture.viewer->ImportsAheadAbandoned(), 0U);
    EXPECT_EQ(fixture.viewer->ChaptersImported(), 1U);
    EXPECT_EQ(fixture.viewer->PagesGivenUp(), giveUp ? 1U : 0U);
    EXPECT_EQ(fixture.Refreshes().back(), RefreshMode::kHalf);
    EXPECT_FALSE(fixture.Said("could not")) << fixture.AllLines();
    EXPECT_EQ(fixture.storage.OpenCount(), 1);  // The bundle, open for reading.
  }
}

TEST(BookViewer, ShowsNothingWhenAnImportAheadFailsAndTheNoteWhenTheReaderReachesTheChapter) {
  Fixture fixture;
  fixture.importAhead = ImportReach::kRestOfBook;
  fixture.EpubBook("book", "/books/book.epub", 3, 3, {0});
  // Remove the EPUB after the viewer has listed the books.
  fixture.Start();
  ASSERT_EQ(fixture.storage.Remove("/books/book.epub"), bn::core::StorageStatus::kOk);
  fixture.Settle();
  ASSERT_EQ(fixture.Where(), "chapter 1 at 0+0");
  const std::size_t shown = fixture.viewer->Shown();
  fixture.Wait(BookViewer::kImportAheadAfterUs);
  EXPECT_TRUE(fixture.Said("book: chapter 2: the viewer could not import it (its EPUB is not on the card)"))
      << fixture.AllLines();
  EXPECT_EQ(fixture.viewer->Shown(), shown);
  EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kNone);
  // Without the EPUB, the viewer cannot import any chapter. It tries no other
  // chapter ahead while the book is open.
  fixture.Wait(BookViewer::kImportAheadAfterUs);
  EXPECT_EQ(fixture.LinesThatBegin("book: chapter 2 has not been imported").size(), 1U);
  EXPECT_EQ(fixture.LinesThatBegin("book: chapter 3 has not been imported").size(), 0U);
  // The import after the press also fails, and the viewer shows a note in place
  // of the chapter.
  fixture.Go(Button::kDown);
  EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kNotImported);
  EXPECT_EQ(fixture.viewer->WhyNotImported(), BookViewer::NotImported::kNoEpub);
  EXPECT_EQ(
      fixture.LinesThatBegin("book: chapter 2: the viewer could not import it (its EPUB is not on the card)").size(),
      2U);
}

TEST(BookViewer, ImportsTheOtherChaptersAheadWhereOneFailsAndThatOneWhenTheReaderReachesIt) {
  Fixture fixture;
  fixture.importAhead = ImportReach::kRestOfBook;
  fixture.giveUpMemory = true;
  // Each chapter has one page, and only the first is imported.
  fixture.EpubBook("book", "/books/book.epub", 3, 5, {0});
  fixture.Start();
  fixture.Settle();
  // The viewer has saved the place and the settings, so the next write is the
  // importer's. The card fails it.
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  ASSERT_FALSE(fixture.viewer->ImportingAhead());
  fixture.storage.failWriteAfter = 0;
  const std::size_t shown = fixture.viewer->Shown();
  fixture.Wait(BookViewer::kImportAheadAfterUs);
  EXPECT_EQ(fixture.storage.writesFailed, 1);
  EXPECT_TRUE(fixture.Said("book: chapter 2: the viewer could not import it (")) << fixture.AllLines();
  EXPECT_EQ(fixture.viewer->Shown(), shown);
  EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kNone);
  // The viewer then imports the next chapter, and does not try chapter 2 ahead
  // again.
  EXPECT_EQ(fixture.viewer->ChaptersImportedAhead(), 1U) << fixture.AllLines();
  EXPECT_EQ(fixture.StateOf("book", 2), ChapterState::kWhole);
  fixture.Wait(BookViewer::kImportAheadAfterUs);
  EXPECT_EQ(fixture.LinesThatBegin("book: chapter 2 has not been imported").size(), 1U) << fixture.AllLines();
  fixture.Go(Button::kDown);
  EXPECT_EQ(fixture.Where(), "chapter 2 at 0+0") << fixture.AllLines();
  EXPECT_EQ(fixture.StateOf("book", 1), ChapterState::kWhole);
  EXPECT_EQ(fixture.viewer->ChaptersImported(), 2U);
}

TEST(BookViewer, ImportsTheOtherChaptersAheadWhereTheCardFailsOnceAsTheImporterOpensTheEpub) {
  Fixture fixture;
  fixture.importAhead = ImportReach::kRestOfBook;
  fixture.giveUpMemory = true;
  fixture.EpubBook("book", "/books/book.epub", 3, 5, {0});
  fixture.Start();
  fixture.Settle();
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  ASSERT_FALSE(fixture.viewer->ImportingAhead());
  // The card fails the first read of the import, which reads the EPUB.
  RestUntilImportingAhead(fixture);
  ASSERT_TRUE(fixture.viewer->ImportingAhead());
  fixture.storage.failReadAfter = 0;
  const std::size_t reads = fixture.storage.reads.size();
  fixture.Settle();
  ASSERT_EQ(fixture.storage.readsFailed, 1);
  ASSERT_EQ(fixture.storage.reads.at(reads).path, "/books/book.epub");
  EXPECT_TRUE(
      fixture.Said("book: chapter 2: the viewer could not import it (the card failed to read the book: failed)"))
      << fixture.AllLines();
  // The failure applies only to chapter 2. The viewer imports the next chapter
  // ahead, and chapter 2 when the reader reaches it.
  EXPECT_EQ(fixture.StateOf("book", 2), ChapterState::kWhole) << fixture.AllLines();
  fixture.Go(Button::kDown);
  EXPECT_EQ(fixture.Where(), "chapter 2 at 0+0") << fixture.AllLines();
  EXPECT_EQ(fixture.StateOf("book", 1), ChapterState::kWhole);
}

TEST(BookViewer, HoldsAPressUntilTheShelfHasOpenedTheBundleAgainAfterACommitAheadFails) {
  for (const bool giveUp : {false, true}) {
    Fixture fixture;
    fixture.giveUpMemory = giveUp;
    // Each chapter has one page, and only the first is imported.
    fixture.EpubBook("book", "/books/book.epub", 3, 5, {0});
    fixture.Start();
    fixture.Settle();
    // The viewer has saved the place and the settings, so the next sync is part
    // of the importer's commit. The card fails every sync.
    fixture.Wait(BookViewer::kSaveAfterUs + 1000);
    fixture.storage.failSyncs = true;
    BeginImportingAhead(fixture);
    ASSERT_TRUE(fixture.viewer->ImportingAhead()) << fixture.AllLines();
    const std::string failed = "book: chapter 2: the viewer could not import it (";
    for (int turn = 0; turn < 10000 && !fixture.Said(failed); ++turn) {
      fixture.display.busy = false;
      fixture.viewer->Tick();
    }
    ASSERT_TRUE(fixture.Said(failed)) << fixture.AllLines();
    fixture.storage.failSyncs = false;
    // The failed commit closed the bundle, and the shelf opens it again. Until
    // then, a press waits.
    EXPECT_FALSE(fixture.viewer->ImportingAhead());
    EXPECT_TRUE(fixture.viewer->WorkWaiting());
    EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kNone);
    fixture.Press(Button::kDown);
    fixture.TickUntilShown();
    // The bundle has no record of the chapter's import, so the viewer imports
    // the chapter after the press.
    EXPECT_EQ(fixture.Where(), "chapter 2 at 0+0") << fixture.AllLines();
    EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kNone);
    EXPECT_EQ(CountSaid(fixture, "book: chapter 2 has not been imported: the viewer imports it"), 1U)
        << fixture.AllLines();
    EXPECT_EQ(fixture.viewer->ChaptersImported(), 1U);
    EXPECT_EQ(fixture.StateOf("book", 1), ChapterState::kWhole);
    // The next time the reader stays on a page, the viewer imports the next
    // chapter ahead.
    fixture.Wait(BookViewer::kImportAheadAfterUs);
    EXPECT_EQ(fixture.viewer->ChaptersImportedAhead(), 1U) << fixture.AllLines();
    EXPECT_EQ(fixture.StateOf("book", 2), ChapterState::kWhole);
    EXPECT_EQ(fixture.LinesThatBegin("book: chapter 2: the viewer could not import it").size(), 1U);
    EXPECT_EQ(fixture.storage.OpenCount(), 1);  // The bundle, open for reading.
  }
}

TEST(BookViewer, ImportsNothingMoreAheadForABookTooLargeForTheImportersMemory) {
  Fixture fixture;
  fixture.importAhead = ImportReach::kRestOfBook;
  fixture.giveUpMemory = true;  // The importer works in the reader's workspace.
  // The test makes the bundle without that workspace, with the first and the
  // third chapters imported.
  fixture.storage.Put("/books/book.epub", bn::test::Epub(bn::test::BookOfTooManyPaths(4)));
  fixture.EpubBook("book", "/books/book.epub", 4, 5, {0, 2});
  fixture.Start();
  fixture.Settle();
  fixture.Wait(BookViewer::kImportAheadAfterUs);
  EXPECT_TRUE(
      fixture.Said("book: chapter 2: the viewer could not import it (the book is too large for the "
                   "importer's memory: the importer cannot open its bundle to add chapters, no memory to keep the "
                   "book's paths)"))
      << fixture.AllLines();
  EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kNone);
  // The import of chapter 2 after a press fails for the same reason. At chapter
  // 3, the viewer does not try to import chapter 4 ahead.
  fixture.Go(Button::kDown);
  EXPECT_EQ(fixture.viewer->WhyNotImported(), BookViewer::NotImported::kTooLarge);
  fixture.Go(Button::kDown);
  EXPECT_EQ(fixture.Where(), "chapter 3 at 0+0") << fixture.AllLines();
  fixture.Wait(BookViewer::kImportAheadAfterUs);
  EXPECT_EQ(fixture.LinesThatBegin("book: chapter 4 has not been imported").size(), 0U) << fixture.AllLines();
}

// Checks the viewer after it failed to allocate the memory of its pages. It
// must do no more work in that turn or for later presses, and the screen
// switcher must not open the library.
void CheckFailedRestore(Fixture& fixture, ChapterState chapter) {
  ASSERT_EQ(fixture.viewer->CurrentState(), State::kFailed) << fixture.AllLines();
  EXPECT_TRUE(fixture.switcher->Resting());
  EXPECT_EQ(fixture.switcher->Library(), nullptr);
  EXPECT_EQ(fixture.storage.OpenCount(), 0);
  EXPECT_EQ(fixture.StateOf("book", 1), chapter);
  const auto calls = fixture.display.calls.size();
  fixture.Press(Button::kConfirm);
  fixture.Press(Button::kConfirm);
  fixture.switcher->Sleep();
  for (int turn = 0; turn < 5; ++turn) {
    fixture.switcher->Tick();
  }
  EXPECT_EQ(fixture.display.calls.size(), calls);
  EXPECT_EQ(fixture.switcher->Library(), nullptr);
  EXPECT_EQ(fixture.viewer->CurrentState(), State::kFailed);
  EXPECT_EQ(fixture.storage.OpenCount(), 0);
}

TEST(BookViewer, StopsWhenPageRestorationFailsAfterForegroundImportOrCancellation) {
  for (const bool cancel : {false, true}) {
    SCOPED_TRACE(cancel);
    Fixture fixture;
    fixture.giveUpMemory = true;
    fixture.EpubBook("book", "/books/book.epub", 2, 5, {0});
    fixture.Start();
    fixture.Settle();
    fixture.viewer->FailDrawerRestore();
    fixture.Press(Button::kDown);
    for (int turn = 0; turn < 1000 && !fixture.viewer->Importing(); ++turn) {
      fixture.switcher->Tick();
    }
    ASSERT_TRUE(fixture.viewer->Importing());
    ASSERT_EQ(fixture.viewer->PagesGivenUp(), 1U);
    if (cancel) {
      fixture.Press(Button::kUp);
    }
    fixture.Settle();
    EXPECT_TRUE(fixture.Said("cannot allocate the memory to set the text after importing the chapter"));
    CheckFailedRestore(fixture, cancel ? ChapterState::kNotImported : ChapterState::kWhole);
  }
}

TEST(BookViewer, StopsWhenPageRestorationFailsAfterImportAheadOrAnInterruption) {
  enum class Request : std::uint8_t { kFinish, kSleep, kBooks };
  for (const auto request : {Request::kFinish, Request::kSleep, Request::kBooks}) {
    SCOPED_TRACE(static_cast<int>(request));
    Fixture fixture;
    fixture.importAhead = ImportReach::kRestOfBook;
    fixture.giveUpMemory = true;
    fixture.EpubBook("book", "/books/book.epub", 2, 12, {0});
    fixture.Start();
    fixture.Settle();
    fixture.viewer->FailDrawerRestore();
    RestUntilImportingAhead(fixture);
    TickSlowly(fixture, 5);
    ASSERT_TRUE(fixture.viewer->ImportingAhead());
    ASSERT_EQ(fixture.viewer->PagesGivenUp(), 1U);
    if (request == Request::kSleep) {
      fixture.switcher->Sleep();
    } else if (request == Request::kBooks) {
      // The first press opens the menu, so the viewer ends the import ahead and
      // allocates the memory of its pages again.
      fixture.Press(Button::kConfirm);
      fixture.Press(Button::kConfirm);
    }
    fixture.Settle();
    EXPECT_TRUE(fixture.Said("cannot allocate the memory to set the text after the import ahead"));
    CheckFailedRestore(fixture, request == Request::kFinish ? ChapterState::kWhole : ChapterState::kNotImported);
  }
}

TEST(BookViewer, AbandonsAnImportAheadToSleep) {
  for (const bool giveUp : {false, true}) {
    Fixture fixture;
    fixture.giveUpMemory = giveUp;
    fixture.EpubBook("book", "/books/book.epub", 2, 12, {0});
    fixture.Start();
    fixture.Settle();
    BeginImportingAhead(fixture);
    TickSlowly(fixture, 5);
    ASSERT_TRUE(fixture.viewer->ImportingAhead()) << fixture.AllLines();
    fixture.viewer->Sleep();
    fixture.Settle();
    EXPECT_EQ(fixture.viewer->CurrentState(), State::kAsleep);
    EXPECT_TRUE(fixture.Said("book: sleep abandons the import ahead")) << fixture.AllLines();
    EXPECT_EQ(fixture.viewer->ImportsAheadAbandoned(), 1U);
    EXPECT_EQ(fixture.StateOf("book", 1), ChapterState::kNotImported);
    EXPECT_EQ(fixture.storage.OpenCount(), 1);  // The bundle, open for reading.
  }
}

TEST(BookViewer, SleepBetweenChaptersReleasesTheImporterWithoutAbandoningAChapter) {
  for (const bool giveUp : {false, true}) {
    Fixture fixture;
    fixture.giveUpMemory = giveUp;
    fixture.EpubBook("book", "/books/book.epub", 3, 12, {0});
    fixture.Start();
    fixture.Settle();
    BeginImportingAhead(fixture);
    // The turn that commits chapter 2 ends before the viewer looks for chapter
    // 3.
    for (int turn = 0; turn < 10000 && fixture.viewer->ChaptersImportedAhead() == 0; ++turn) {
      fixture.viewer->Tick();
    }
    ASSERT_EQ(fixture.viewer->ChaptersImportedAhead(), 1U) << fixture.AllLines();
    ASSERT_TRUE(fixture.viewer->ImportingAhead());
    fixture.viewer->Sleep();
    fixture.Settle();
    EXPECT_EQ(fixture.viewer->CurrentState(), State::kAsleep);
    EXPECT_FALSE(fixture.viewer->ImportingAhead());
    EXPECT_EQ(fixture.viewer->ImportsAheadAbandoned(), 0U);
    EXPECT_EQ(fixture.StateOf("book", 1), ChapterState::kWhole);
    EXPECT_EQ(fixture.StateOf("book", 2), ChapterState::kNotImported);
    EXPECT_EQ(fixture.storage.OpenCount(), 1);
  }
}

TEST(BookViewer, IsIdleWhileAPageRestsBeforeAnImportAheadAndNotWhileItImports) {
  for (const bool giveUp : {false, true}) {
    Fixture fixture;
    fixture.importAhead = ImportReach::kRestOfBook;
    fixture.giveUpMemory = giveUp;
    // Only the second chapter is imported, and the book was left there. With
    // PSRAM, Up would end an import ahead, because it needs the first. The
    // chapters are so long that their imports take many steps.
    fixture.EpubBook("book", "/books/book.epub", 3, 600, {1});
    LeaveBookIn(fixture, 1);
    fixture.Start();
    fixture.Settle();
    // Once the viewer has saved the place, the device may sleep lightly until
    // the viewer begins to import ahead.
    fixture.Wait(BookViewer::kSaveAfterUs + 1000);
    ASSERT_FALSE(fixture.viewer->ImportingAhead());
    EXPECT_TRUE(fixture.viewer->Idle()) << "giveUp " << giveUp;
    RestUntilImportingAhead(fixture);
    ASSERT_TRUE(fixture.viewer->ImportingAhead()) << fixture.AllLines();
    EXPECT_FALSE(fixture.viewer->Idle()) << "giveUp " << giveUp;
    TickSlowly(fixture, 5);
    ASSERT_TRUE(fixture.viewer->ImportingAhead()) << fixture.AllLines();
    EXPECT_FALSE(fixture.viewer->Idle()) << "giveUp " << giveUp;
    // The viewer is idle again once every chapter is imported and, without
    // PSRAM, the finder has opened the chapter shown again.
    fixture.Settle();
    EXPECT_EQ(fixture.viewer->ChaptersImportedAhead(), 2U) << fixture.AllLines();
    EXPECT_TRUE(fixture.viewer->Idle()) << "giveUp " << giveUp;
  }
}

TEST(BookViewer, AbandonsAnImportAheadForAnotherBookChosenInTheMenu) {
  Fixture fixture;
  // The second chapter of the first book is so long that the importer writes
  // pages of its segment before it commits the chapter. The second book is
  // fully imported.
  fixture.EpubBook("a-book", "/books/a-book.epub", 2, 600, {0});
  fixture.EpubBook("b-book", "/books/b-book.epub", 2, 5, {0, 1});
  const std::size_t made = fixture.storage.Contents(Fixture::BundleOf("a-book")).size();
  fixture.Start();
  fixture.Settle();
  ASSERT_EQ(fixture.BookPlace(), 0U);
  BeginImportingAhead(fixture);
  TickUntilWritten(fixture, "a-book", made);
  ASSERT_GT(fixture.storage.Contents(Fixture::BundleOf("a-book")).size(), made);
  ASSERT_TRUE(fixture.viewer->ImportingAhead()) << fixture.AllLines();
  // The importer fits beside the memory of the pages. So the press that opens
  // the menu pauses the import, and the library abandons it.
  ASSERT_TRUE(fixture.Choose({"Library", "b-book"}));
  EXPECT_EQ(fixture.BookPlace(), 1U);
  EXPECT_EQ(CountSaid(fixture, "book: chapter 2: a press pauses its import ahead"), 1U) << fixture.AllLines();
  EXPECT_TRUE(fixture.Said("book: the library abandons the import ahead")) << fixture.AllLines();
  EXPECT_FALSE(fixture.viewer->ImportingAhead());
  EXPECT_EQ(fixture.viewer->ImportsAheadAbandoned(), 1U);
  EXPECT_EQ(fixture.viewer->ChaptersImportedAhead(), 0U);
  // The first book's bundle has no record of what the importer wrote, and the
  // only open file is the other book's bundle.
  EXPECT_EQ(fixture.StateOf("a-book", 1), ChapterState::kNotImported);
  EXPECT_EQ(fixture.storage.OpenCount(), 1);
  EXPECT_FALSE(fixture.Said("could not")) << fixture.AllLines();
}

TEST(BookViewer, AbandonsAnImportAheadWhereAPressReachesAnotherChapterThatHasNotBeenImported) {
  Fixture fixture;
  fixture.importAhead = ImportReach::kRestOfBook;
  // Each chapter is so long that the importer writes pages of its segment
  // before it commits the chapter. Only the third is imported, and the book was
  // left there.
  fixture.EpubBook("book", "/books/book.epub", 4, 600, {2});
  const std::size_t made = fixture.storage.Contents(Fixture::BundleOf("book")).size();
  LeaveBookIn(fixture, 2);
  fixture.Start();
  fixture.Settle();
  ASSERT_EQ(fixture.Where(), "chapter 3 at 0+0") << fixture.AllLines();
  // The viewer begins with chapter 4.
  RestUntilImportingAhead(fixture);
  TickUntilWritten(fixture, "book", made);
  ASSERT_GT(fixture.storage.Contents(Fixture::BundleOf("book")).size(), made);
  ASSERT_TRUE(fixture.viewer->ImportingAhead()) << fixture.AllLines();
  // Up from the chapter's first page reaches chapter 2, which is not imported
  // either. The viewer has only one importer, so it abandons the import ahead
  // and imports chapter 2.
  fixture.Go(Button::kUp);
  EXPECT_TRUE(
      fixture.Said("book: chapter 2 has not been imported either: the viewer abandons the import ahead of chapter 4"))
      << fixture.AllLines();
  EXPECT_TRUE(fixture.Where().starts_with("chapter 2 at ")) << fixture.Where();
  EXPECT_EQ(fixture.viewer->ImportsAheadAbandoned(), 1U);
  EXPECT_EQ(fixture.viewer->ChaptersImportedAhead(), 0U);
  EXPECT_EQ(fixture.viewer->ChaptersImported(), 1U);
  EXPECT_EQ(fixture.StateOf("book", 1), ChapterState::kWhole);
  EXPECT_EQ(fixture.StateOf("book", 3), ChapterState::kNotImported);
  // The next time the reader stays on a page, the viewer imports chapter 4 from
  // its beginning, and then chapter 1.
  fixture.Wait(BookViewer::kImportAheadAfterUs);
  EXPECT_EQ(fixture.viewer->ChaptersImportedAhead(), 2U) << fixture.AllLines();
  EXPECT_EQ(fixture.StateOf("book", 3), ChapterState::kWhole);
  EXPECT_EQ(fixture.StateOf("book", 0), ChapterState::kWhole);
  EXPECT_FALSE(fixture.Said("could not")) << fixture.AllLines();
  EXPECT_EQ(fixture.storage.OpenCount(), 1);  // The bundle, open for reading.
}

TEST(BookViewer, TurnsPagesWhileAPressPausesAnImportAheadThatHasWrittenPartOfTheChapter) {
  // The importer fits beside the memory of the pages, so a press pauses the
  // import ahead. The finder then reads the chapter shown through the same file
  // through which the importer writes the next chapter. The pages must be the
  // same as without an import ahead.
  std::array<std::vector<std::string>, 2> where;
  std::array<std::vector<std::vector<std::uint8_t>>, 2> glass;
  for (std::size_t run = 0; run < 2; ++run) {
    Fixture fixture;
    fixture.drawAhead = true;
    // The second chapter is so long that the importer writes pages of its
    // segment before it commits the chapter.
    fixture.EpubBook("book", "/books/book.epub", 2, 600, {0});
    const std::size_t made = fixture.storage.Contents(Fixture::BundleOf("book")).size();
    fixture.Start();
    fixture.Settle();
    const auto keep = [&] {
      where[run].push_back(fixture.Where());
      glass[run].push_back(fixture.display.shownLevels);
    };
    keep();
    if (run == 1) {
      BeginImportingAhead(fixture);
      TickUntilWritten(fixture, "book", made);
      ASSERT_GT(fixture.storage.Contents(Fixture::BundleOf("book")).size(), made);
      ASSERT_TRUE(fixture.viewer->ImportingAhead()) << fixture.AllLines();
    }
    // Each press comes before the import continues.
    for (const Button button : {Button::kDown, Button::kDown, Button::kUp}) {
      fixture.Press(button);
      fixture.TickUntilShown();
      keep();
    }
    if (run == 1) {
      // The viewer has the bundle open for writing, so the test cannot open it
      // to read the chapter's record.
      EXPECT_EQ(CountSaid(fixture, "book: chapter 2: a press pauses its import ahead"), 1U) << fixture.AllLines();
      EXPECT_TRUE(fixture.viewer->ImportingAhead());
      // Without a press, the import continues and commits the chapter.
      fixture.Settle();
      EXPECT_EQ(fixture.viewer->ChaptersImportedAhead(), 1U) << fixture.AllLines();
      EXPECT_EQ(fixture.viewer->ImportsAheadAbandoned(), 0U);
      EXPECT_EQ(fixture.StateOf("book", 1), ChapterState::kWhole);
    }
    for (const Button button : {Button::kDown, Button::kRight, Button::kDown, Button::kDown, Button::kUp}) {
      fixture.Go(button);
      keep();
    }
    EXPECT_EQ(fixture.viewer->ChaptersImported(), 1U) << fixture.AllLines();
    EXPECT_FALSE(fixture.Said("could not")) << fixture.AllLines();
    EXPECT_EQ(fixture.storage.OpenCount(), 1);  // The bundle, open for reading.
  }
  ASSERT_EQ(where[0].size(), where[1].size());
  for (std::size_t i = 0; i < where[0].size(); ++i) {
    EXPECT_EQ(where[1][i], where[0][i]) << "after press " << i;
    EXPECT_TRUE(glass[1][i] == glass[0][i]) << "after press " << i << ", at " << where[0][i];
  }
}

TEST(BookViewer, ImportsTheRestOfTheBookAheadOfATour) {
  Fixture touring;
  touring.tour = true;
  touring.importAhead = ImportReach::kRestOfBook;
  touring.drawAhead = true;
  touring.giveUpMemory = true;
  // Each chapter has one page, and only the first is imported. The tour turns
  // forward through all of them.
  touring.EpubBook("book", "/books/book.epub", 4, 5, {0});
  touring.Start();
  touring.Settle();
  ASSERT_TRUE(touring.viewer->TourDone()) << touring.AllLines();
  // On a tour, an import ahead begins without a delay, and the next page turn
  // waits for its end. So the viewer imports every chapter before the first
  // page turn, and opens the EPUB only once.
  EXPECT_EQ(touring.viewer->ChaptersImportedAhead(), 3U) << touring.AllLines();
  EXPECT_EQ(touring.viewer->ChaptersImported(), 3U);
  EXPECT_EQ(touring.viewer->ImportsAheadAbandoned(), 0U);
  EXPECT_EQ(touring.viewer->PagesGivenUp(), 1U);
  EXPECT_EQ(touring.LinesThatBegin("book: chapter 2: the viewer imports it from ").size(), 1U);
  for (const int chapter : {2, 3, 4}) {
    EXPECT_EQ(CountSaid(touring,
                        "book: chapter " + std::to_string(chapter) + " has not been imported: the viewer imports it"),
              0U);
  }
}

TEST(BookViewer, ReportsInlinePicturesOnAPageKeptWhileImportingAhead) {
  Fixture fixture;
  fixture.drawAhead = true;
  fixture.importAhead = ImportReach::kNextChapter;
  fixture.giveUpMemory = true;
  bn::test::BookChapter chapter = bn::test::viewer::Short(9);
  bn::test::BookBlock block;
  block.pieces = {bn::test::BookText("xx"), bn::test::BookPicture(0, 8, 8), bn::test::BookText("xx")};
  chapter.blocks.push_back(block);
  for (int paragraph = 0; paragraph < 16; ++paragraph) {
    chapter.blocks.push_back(bn::test::BookParagraph("xx"));
  }
  const std::vector<bn::test::PictureFile> files = {
      {.name = "OEBPS/a.png", .bytes = bn::test::viewer::LevelsPng(15, 15)}};
  ASSERT_TRUE(bn::test::PutPictureBook(fixture.storage, "/books/book.epub", Fixture::BundleOf("book"), files,
                                       {chapter, {.imported = false, .blocks = {}}}));
  fixture.Start();
  fixture.Settle();
  RestUntilImportingAhead(fixture);
  ASSERT_TRUE(fixture.viewer->ImportingAhead()) << fixture.AllLines();
  EXPECT_TRUE(fixture.LinesThatBegin("book: picture ").empty());
  fixture.Go(Button::kDown);
  ASSERT_TRUE(fixture.Said("book: Down shows the page written ahead")) << fixture.AllLines();
  EXPECT_EQ(fixture.Where(), "chapter 1 at 9+0");
  EXPECT_EQ(bn::test::viewer::PictureTop(fixture, 24 + 30, 15, 15), 24 + 26 - 15) << fixture.AllLines();
  EXPECT_EQ(fixture.LinesThatBegin("book: the viewer reads its pictures from /books/book.epub").size(), 1U);
  EXPECT_EQ(fixture.LinesThatBegin("book: picture 1 of 1, ").size(), 1U);
  EXPECT_EQ(fixture.LinesThatBegin("book: 1 picture on the page, ready in 0 ms (made ahead in ").size(), 1U)
      << fixture.AllLines();
}

}  // namespace
