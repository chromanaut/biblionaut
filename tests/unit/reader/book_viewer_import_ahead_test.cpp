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

// The chapters that the book viewer imports ahead.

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

// Lets the page shown rest until the viewer may import ahead, and runs turns
// of the loop, with the panel at rest, until the viewer has begun importing.
void RestUntilImportingAhead(Fixture& fixture) {
  fixture.clock.now += BookViewer::kImportAheadAfterUs;
  for (int turn = 0; turn < 100000 && !fixture.viewer->ImportingAhead(); ++turn) {
    fixture.display.busy = false;
    fixture.viewer->Tick();
  }
}

// Runs `turns` turns of the loop, with the panel at rest, where each reading
// of the clock advances it 10 ms: one step of the importer to a turn.
void TickSlowly(Fixture& fixture, int turns) {
  fixture.clock.step = 10'000;
  for (int turn = 0; turn < turns; ++turn) {
    fixture.display.busy = false;
    fixture.viewer->Tick();
  }
  fixture.clock.step = SteppingClock{}.step;
}

// Runs turns of the loop, as TickSlowly() does, until the importer has written
// part of a chapter into the bundle of the book `name`, whose size was `made`.
void TickUntilWritten(Fixture& fixture, const std::string& name, std::size_t made) {
  const std::string bundle = Fixture::BundleOf(name);
  fixture.clock.step = 10'000;
  for (int turn = 0; turn < 10000 && fixture.storage.Contents(bundle).size() == made; ++turn) {
    fixture.display.busy = false;
    fixture.viewer->Tick();
  }
  fixture.clock.step = SteppingClock{}.step;
}

// How many of the lines logged are `line`, and nothing more.
std::size_t CountSaid(const Fixture& fixture, const std::string& line) {
  const std::vector<std::string> lines = fixture.Lines();
  return static_cast<std::size_t>(std::count(lines.begin(), lines.end(), line));
}

TEST(BookViewer, TakesOverTheChapterWaitingOnTheWorkerWhenTheReaderTurnsToIt) {
  bn::test::ControlledJobs worker;
  worker.held = true;
  worker.wakes = true;
  Fixture fixture;
  fixture.importAhead = ImportReach::kNextChapter;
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
  RestUntilImportingAhead(fixture);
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
  // Chapters of a page each, of which only the first is imported.
  fixture.EpubBook("book", "/books/book.epub", 3, 5, {0});
  fixture.Start();
  fixture.Settle();
  ASSERT_EQ(fixture.Where(), "chapter 1 at 0+0") << fixture.AllLines();
  // The viewer imports nothing ahead until the page has rested for
  // kImportAheadAfterUs, and has no work waiting meanwhile.
  fixture.Wait(BookViewer::kImportAheadAfterUs / 2);
  EXPECT_FALSE(fixture.Said("imports it ahead")) << fixture.AllLines();
  EXPECT_FALSE(fixture.viewer->WorkWaiting());
  EXPECT_TRUE(fixture.viewer->Idle()) << "a future import allows light sleep";
  fixture.clock.now += BookViewer::kImportAheadAfterUs / 2;
  EXPECT_TRUE(fixture.viewer->WorkWaiting());
  EXPECT_FALSE(fixture.viewer->Idle());
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->ChaptersImportedAhead(), 1U) << fixture.AllLines();
  EXPECT_TRUE(fixture.Said("book: chapter 2 has not been imported: the viewer imports it ahead"));
  EXPECT_TRUE(fixture.Said("book: chapter 2 imported in "));
  // Only the chapter that Down reaches.
  EXPECT_EQ(fixture.StateOf("book", 1), ChapterState::kWhole);
  EXPECT_EQ(fixture.StateOf("book", 2), ChapterState::kNotImported);
  EXPECT_FALSE(fixture.viewer->ImportingAhead());
  // The page stays, the panel shows nothing more, and the importer fits beside
  // the viewer's memory.
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
  EXPECT_EQ(fixture.Refreshes().size(), 1U);
  EXPECT_EQ(fixture.viewer->PagesGivenUp(), 0U);
  EXPECT_EQ(fixture.viewer->MemoryGivenUp(), 0U);
  // Down shows the chapter's first page with no import at the press.
  fixture.Go(Button::kDown);
  EXPECT_EQ(fixture.Where(), "chapter 2 at 0+0");
  EXPECT_EQ(CountSaid(fixture, "book: chapter 2 has not been imported: the viewer imports it"), 0U);
  EXPECT_EQ(fixture.viewer->ChaptersImported(), 1U);
  // The viewer imports the chapter after it ahead in turn.
  fixture.Wait(BookViewer::kImportAheadAfterUs);
  EXPECT_EQ(fixture.viewer->ChaptersImportedAhead(), 2U) << fixture.AllLines();
  fixture.Go(Button::kDown);
  EXPECT_EQ(fixture.Where(), "chapter 3 at 0+0");
  // From the book's last chapter there is nothing to import ahead.
  fixture.Wait(BookViewer::kImportAheadAfterUs);
  EXPECT_EQ(fixture.viewer->ChaptersImported(), 2U);
  EXPECT_FALSE(fixture.Said("could not")) << fixture.AllLines();
  EXPECT_EQ(fixture.storage.OpenCount(), 1);  // The bundle, read.
}

TEST(BookViewer, ImportsTheRestOfTheBookAheadOutwardFromTheChapterShownWithTheEpubOpenedOnce) {
  Fixture fixture;
  fixture.importAhead = ImportReach::kRestOfBook;
  // Chapters of a page each, of which only the third is imported, where the
  // book was left.
  fixture.EpubBook("book", "/books/book.epub", 5, 5, {2});
  SavedPlace place;
  bn::epub::PlaceTheBook(fixture.AboutOf("book"), place);
  place.chapter = 2;
  ASSERT_EQ(bn::core::MakeDirectories(fixture.storage, bn::reader::kPlaceFolder), bn::core::StorageStatus::kOk);
  bn::epub::PlaceFile file(fixture.storage);
  ASSERT_EQ(file.Write(Fixture::PlaceOf("book"), place), bn::epub::PlaceStatus::kOk);
  fixture.Start();
  fixture.Settle();
  ASSERT_EQ(fixture.Where(), "chapter 3 at 0+0") << fixture.AllLines();
  fixture.Wait(BookViewer::kImportAheadAfterUs);
  EXPECT_EQ(fixture.viewer->ChaptersImportedAhead(), 4U) << fixture.AllLines();
  EXPECT_FALSE(fixture.viewer->ImportingAhead());
  // The chapters after the one shown, nearest first, then those before it,
  // with the EPUB opened once.
  std::vector<std::string> imports;
  for (const std::string& line : fixture.LinesThatBegin("book: chapter ")) {
    // The time that each import took differs from one run to the next.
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
  // Every chapter is imported: the viewer has nothing more to do ahead.
  EXPECT_FALSE(fixture.viewer->WorkWaiting());
  const std::size_t said = fixture.Lines().size();
  fixture.Wait(BookViewer::kImportAheadAfterUs);
  EXPECT_EQ(fixture.Lines().size(), said) << fixture.AllLines();
  // Down and Up reach chapters with no import at the press.
  fixture.Go(Button::kDown);
  EXPECT_EQ(fixture.Where(), "chapter 4 at 0+0");
  fixture.Go(Button::kUp);
  fixture.Go(Button::kUp);
  EXPECT_EQ(fixture.Where(), "chapter 2 at 0+0");
  EXPECT_EQ(fixture.viewer->ChaptersImported(), 4U);
  EXPECT_FALSE(fixture.Said("could not")) << fixture.AllLines();
  EXPECT_EQ(fixture.storage.OpenCount(), 1);  // The bundle, read.
}

TEST(BookViewer, ShowsThePageWrittenAheadForDownDuringAnImportAheadWithItsPagesMemoryFreed) {
  // The same presses with an import ahead and without one: the same pages,
  // and the same panel after each press.
  std::array<std::vector<std::string>, 2> where;
  std::array<std::vector<std::vector<std::uint8_t>>, 2> glass;
  for (std::size_t run = 0; run < 2; ++run) {
    Fixture fixture;
    fixture.importAhead = run == 1 ? ImportReach::kRestOfBook : ImportReach::kNothing;
    fixture.drawAhead = true;
    fixture.giveUpMemory = true;
    // A first chapter, imported, and a second that is not, each long enough
    // that the importer writes pages of its segment before it commits it.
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
      // The panel showed the page that it had written ahead, and the import
      // waits for the next rest.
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
    EXPECT_EQ(fixture.storage.OpenCount(), 1);  // The bundle, read.
  }
  ASSERT_EQ(where[0].size(), where[1].size());
  for (std::size_t i = 0; i < where[0].size(); ++i) {
    EXPECT_EQ(where[1][i], where[0][i]) << "after press " << i;
    EXPECT_TRUE(glass[1][i] == glass[0][i]) << "after press " << i << ", at " << where[0][i];
  }
}

// ---- A long chapter's start ----

// Puts an EPUB on the card whose chapters are so long that the viewer imports
// the first page of each by itself, and makes its bundle with the chapters in
// `imported`.
void LongChapters(Fixture& fixture, std::size_t chapters, const std::vector<std::size_t>& imported = {}) {
  constexpr std::size_t kParagraphs = 4000;
  fixture.storage.Put("/books/book.epub",
                      bn::test::Epub(bn::test::BookOfChapters(chapters, kParagraphs, "xx xx xx xx")));
  fixture.EpubBook("book", "/books/book.epub", chapters, kParagraphs, imported);
}

TEST(BookViewer, ShowsTheSamePagesFromAChaptersStartAsFromAllOfIt) {
  // The same presses in a book that is imported, in one whose chapters the
  // viewer imports only at a press, and in one whose chapters it also imports
  // ahead; with its pages' memory freed for each import, and without.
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
      EXPECT_EQ(fixture.storage.OpenCount(), 1);  // The bundle, read.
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
  // The viewer imports all of each chapter ahead, not its start.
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
  // Down shows the page that the panel holds, and Down again needs the chapter.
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
    // Two chapters of a page each, and the second replaced by a long one.
    std::vector<bn::test::BookFile> files = bn::test::BookOfChapters(2, 5, "xx xx xx xx");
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
    fixture.EpubBook("book", "/books/book.epub", 2, 5, {0});
    fixture.Start();
    fixture.Settle();
    RestUntilImportingAhead(fixture);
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
    // The page is drawn again, now that the rest of the chapter may be imported.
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
  // Each chapter fills several segment pages before the importer commits
  // it. Chapter one also settles the body class, so the later imports leave
  // the layout of the page drawn ahead unchanged.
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
  // At the next rest, the viewer imports the rest of chapter 2, frees the
  // importer and allocates its pages' memory again before chapter 3, lays out
  // the pages around the page shown ahead again, and then imports chapter 3
  // with its pages' memory freed again.
  fixture.Wait(BookViewer::kImportAheadAfterUs);
  EXPECT_EQ(fixture.viewer->ChaptersImportedAhead(), 2U) << fixture.AllLines();
  EXPECT_EQ(fixture.viewer->PagesGivenUp(), 2U);
  EXPECT_EQ(fixture.LinesThatBegin("book: chapter 2: the viewer imports it from ").size(), 1U);
  EXPECT_EQ(fixture.LinesThatBegin("book: chapter 3: the viewer imports it from ").size(), 1U);
  EXPECT_EQ(fixture.StateOf("book", 1), ChapterState::kWhole);
  EXPECT_EQ(fixture.StateOf("book", 2), ChapterState::kWhole);
  // With every chapter imported, the viewer allocated its pages' memory
  // again, and Down shows the page after, laid out and drawn ahead.
  EXPECT_FALSE(fixture.viewer->ImportingAhead());
  ASSERT_EQ(fixture.Where(), "chapter 1 at 5+0");
  fixture.Go(Button::kDown);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 10+0");
  const std::string page = fixture.LinesThatBegin("book: chapter 1 at 10+0").back();
  EXPECT_NE(page.find("(laid out ahead in "), std::string::npos) << page;
  EXPECT_NE(page.find("(drawn ahead in "), std::string::npos) << page;
  EXPECT_FALSE(fixture.Said("could not")) << fixture.AllLines();
}

// Lets the viewer finish importing ahead, and then runs the loop until it
// settles, where each reading of the clock advances it 5 ms, as long as a turn
// that works ahead may take. So opening the chapter shown again takes several
// turns, as it does on a device.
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
  // Without PSRAM, Down and Up each show a page laid out ahead after an import
  // ahead.
  for (const Button button : {Button::kDown, Button::kUp}) {
    Fixture fixture;
    // The third chapter stays without an import, so that the book's body class
    // stays undetermined and the viewer keeps its pages.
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

// The image of the serif, the sans and the fallback that most tests use, with
// the monospace face in its four styles. The smaller serif, which the lines
// above and below a page are in, has digits, each a pixel wider than the one
// before it, so that the panel shows which number it has.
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

// A page of its own, in four styles of the face that `family` names.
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
  // The page shown has the serif in four styles, the pages before and after it
  // have the monospace face in four, and the lines above and below a page are
  // in a smaller serif. The panel is the same after each press whether the
  // finder opens the chapter again in one turn after the import ahead or in
  // several.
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
    // The title is in the letter that the test images draw in gray.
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
  // The header and footer are as dark, and the panel keeps nothing of the page
  // number before.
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
  EXPECT_EQ(fixture.storage.OpenCount(), 1);  // The bundle, read.
  // The viewer begins the import again at the next rest, from its start.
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
    // Five lines fit on each page. The prepared page is the second.
    fixture.EpubBook("book", "/books/book.epub", 2, last ? 10 : 12, {0});
    fixture.Start();
    fixture.Settle();
    RestUntilImportingAhead(fixture);
    TickSlowly(fixture, 5);
    ASSERT_TRUE(fixture.viewer->ImportingAhead());
    fixture.Go(Button::kDown);
    ASSERT_EQ(fixture.Where(), "chapter 1 at 5+0") << fixture.AllLines();
    ASSERT_TRUE(fixture.viewer->ImportingAhead()) << fixture.AllLines();

    // Press again before the next rest. The panel has no more prepared pages.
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
  // The first two chapters of a page and of two pages, imported, and a third
  // that is not.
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

  // The import goes on at the next rest, and then the viewer prepares the pages
  // around the page shown.
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  EXPECT_EQ(fixture.LeftAt("book"), "chapter 2 at 0+0");
  fixture.Wait(BookViewer::kImportAheadAfterUs);
  EXPECT_FALSE(fixture.viewer->ImportingAhead());
  EXPECT_EQ(fixture.StateOf("book", 2), ChapterState::kWhole);
  EXPECT_EQ(fixture.viewer->ChaptersImportedAhead(), 1U);
  // The book's body face is known now that all its chapters are imported, and
  // the viewer lays the next page out for it at the press.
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
  using Op = bn::test::FakeDisplay::Op;
  Fixture fixture;
  fixture.importAhead = ImportReach::kRestOfBook;
  fixture.drawAhead = true;
  // Chapters of a page each.
  fixture.EpubBook("book", "/books/book.epub", 4, 5, {0, 1});
  fixture.Start();
  fixture.Settle();
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  ASSERT_FALSE(fixture.viewer->ImportingAhead());
  // The next chapter's first page is in the panel's spare plane. The card fails
  // the third chapter's import, so the book's body face stays unknown, and the
  // page stays right once the import ahead is over.
  const std::size_t written = fixture.display.Count(Op::kWrite);
  fixture.storage.failWriteAfter = 0;
  fixture.Wait(BookViewer::kImportAheadAfterUs);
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
    // Chapters of a page each, of which the viewer imports the next one while
    // one is shown. The last is never imported, so the book's body face stays
    // unknown.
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
    // Chapters of a page each.
    fixture.EpubBook("book", "/books/book.epub", 2, 5, {0});
    fixture.Start();
    fixture.Settle();
    ASSERT_EQ(fixture.Where(), "chapter 1 at 0+0");
    RestUntilImportingAhead(fixture);
    TickSlowly(fixture, 5);
    ASSERT_TRUE(fixture.viewer->ImportingAhead()) << fixture.AllLines();
    fixture.Go(Button::kDown);
    // The reader waits only for what is left of the import.
    EXPECT_EQ(fixture.Where(), "chapter 2 at 0+0") << fixture.AllLines();
    EXPECT_TRUE(fixture.Said("book: chapter 2: the viewer goes on with its import ahead")) << fixture.AllLines();
    EXPECT_TRUE(fixture.Said("book: chapter 2 imported in ")) << fixture.AllLines();
    EXPECT_EQ(fixture.LinesThatBegin("book: chapter 2 has not been imported").size(), 1U);
    EXPECT_EQ(fixture.viewer->ImportsAheadAbandoned(), 0U);
    EXPECT_EQ(fixture.viewer->ChaptersImported(), 1U);
    EXPECT_EQ(fixture.viewer->PagesGivenUp(), giveUp ? 1U : 0U);
    EXPECT_EQ(fixture.Refreshes().back(), RefreshMode::kHalf);
    EXPECT_FALSE(fixture.Said("could not")) << fixture.AllLines();
    EXPECT_EQ(fixture.storage.OpenCount(), 1);  // The bundle, read.
  }
}

TEST(BookViewer, ShowsNothingWhenAnImportAheadFailsAndTheNoteWhenTheReaderReachesTheChapter) {
  Fixture fixture;
  fixture.importAhead = ImportReach::kRestOfBook;
  fixture.EpubBook("book", "/books/book.epub", 3, 3, {0});
  // The EPUB is removed once the viewer has listed the books.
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
  // Without its EPUB, no chapter of the book can be imported: the viewer
  // imports nothing more ahead while the book is open.
  fixture.Wait(BookViewer::kImportAheadAfterUs);
  EXPECT_EQ(fixture.LinesThatBegin("book: chapter 2 has not been imported").size(), 1U);
  EXPECT_EQ(fixture.LinesThatBegin("book: chapter 3 has not been imported").size(), 0U);
  // The import at the press fails too, and shows its note at the chapter.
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
  // Chapters of a page each, of which only the first is imported.
  fixture.EpubBook("book", "/books/book.epub", 3, 5, {0});
  fixture.Start();
  fixture.Settle();
  // Once the viewer has saved the page's place and its settings, the card
  // fails the next write, which is the import's.
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  ASSERT_FALSE(fixture.viewer->ImportingAhead());
  fixture.storage.failWriteAfter = 0;
  const std::size_t shown = fixture.viewer->Shown();
  fixture.Wait(BookViewer::kImportAheadAfterUs);
  EXPECT_EQ(fixture.storage.writesFailed, 1);
  EXPECT_TRUE(fixture.Said("book: chapter 2: the viewer could not import it (")) << fixture.AllLines();
  EXPECT_EQ(fixture.viewer->Shown(), shown);
  EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kNone);
  // The viewer goes on with the next chapter, and does not try chapter 2
  // ahead again.
  EXPECT_EQ(fixture.viewer->ChaptersImportedAhead(), 1U) << fixture.AllLines();
  EXPECT_EQ(fixture.StateOf("book", 2), ChapterState::kWhole);
  fixture.Wait(BookViewer::kImportAheadAfterUs);
  EXPECT_EQ(fixture.LinesThatBegin("book: chapter 2 has not been imported").size(), 1U) << fixture.AllLines();
  // The import at the press imports it.
  fixture.Go(Button::kDown);
  EXPECT_EQ(fixture.Where(), "chapter 2 at 0+0") << fixture.AllLines();
  EXPECT_EQ(fixture.StateOf("book", 1), ChapterState::kWhole);
  EXPECT_EQ(fixture.viewer->ChaptersImported(), 2U);
}

TEST(BookViewer, ImportsTheOtherChaptersAheadWhereTheCardFailsOnceAsTheImporterOpensTheEpub) {
  Fixture fixture;
  fixture.importAhead = ImportReach::kRestOfBook;
  fixture.EpubBook("book", "/books/book.epub", 3, 5, {0});
  fixture.Start();
  fixture.Settle();
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  ASSERT_FALSE(fixture.viewer->ImportingAhead());
  // The card fails the import's first read, which is of the EPUB.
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
  // The book is not given up: the viewer imports the next chapter, and
  // chapter 2 once the reader reaches it.
  EXPECT_EQ(fixture.StateOf("book", 2), ChapterState::kWhole) << fixture.AllLines();
  fixture.Go(Button::kDown);
  EXPECT_EQ(fixture.Where(), "chapter 2 at 0+0") << fixture.AllLines();
  EXPECT_EQ(fixture.StateOf("book", 1), ChapterState::kWhole);
}

TEST(BookViewer, HoldsAPressUntilTheShelfHasOpenedTheBundleAgainAfterACommitAheadFails) {
  for (const bool giveUp : {false, true}) {
    Fixture fixture;
    fixture.importAhead = ImportReach::kRestOfBook;
    fixture.giveUpMemory = giveUp;
    // Chapters of a page each, of which only the first is imported.
    fixture.EpubBook("book", "/books/book.epub", 3, 5, {0});
    fixture.Start();
    fixture.Settle();
    // Once the viewer has saved the page's place and its settings, the card
    // fails every sync, the first of which is the commit's.
    fixture.Wait(BookViewer::kSaveAfterUs + 1000);
    ASSERT_FALSE(fixture.viewer->ImportingAhead());
    fixture.storage.failSyncs = true;
    RestUntilImportingAhead(fixture);
    ASSERT_TRUE(fixture.viewer->ImportingAhead()) << fixture.AllLines();
    const std::string failed = "book: chapter 2: the viewer could not import it (";
    for (int turn = 0; turn < 10000 && !fixture.Said(failed); ++turn) {
      fixture.display.busy = false;
      fixture.viewer->Tick();
    }
    ASSERT_TRUE(fixture.Said(failed)) << fixture.AllLines();
    fixture.storage.failSyncs = false;
    // The commit that failed closed the bundle, and the shelf opens it again:
    // a press made meanwhile waits until it has.
    EXPECT_FALSE(fixture.viewer->ImportingAhead());
    EXPECT_TRUE(fixture.viewer->WorkWaiting());
    EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kNone);
    fixture.Go(Button::kDown);
    // The bundle records nothing of the chapter, which the viewer imports at
    // the press.
    EXPECT_EQ(fixture.Where(), "chapter 2 at 0+0") << fixture.AllLines();
    EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kNone);
    EXPECT_EQ(CountSaid(fixture, "book: chapter 2 has not been imported: the viewer imports it"), 1U)
        << fixture.AllLines();
    EXPECT_EQ(fixture.viewer->ChaptersImported(), 1U);
    EXPECT_EQ(fixture.StateOf("book", 1), ChapterState::kWhole);
    // The viewer goes on with the next chapter ahead at the next rest.
    fixture.Wait(BookViewer::kImportAheadAfterUs);
    EXPECT_EQ(fixture.viewer->ChaptersImportedAhead(), 1U) << fixture.AllLines();
    EXPECT_EQ(fixture.StateOf("book", 2), ChapterState::kWhole);
    EXPECT_EQ(fixture.LinesThatBegin("book: chapter 2: the viewer could not import it").size(), 1U);
    EXPECT_EQ(fixture.storage.OpenCount(), 1);  // The bundle, read.
  }
}

TEST(BookViewer, ImportsNothingMoreAheadForABookTooLargeForTheImportersMemory) {
  Fixture fixture;
  fixture.importAhead = ImportReach::kRestOfBook;
  fixture.giveUpMemory = true;  // The importer works in the reader's workspace.
  // A bundle made elsewhere, with the first and the third chapters imported.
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
  // Past chapter 2, whose import at the press fails the same way, to chapter
  // 3: the viewer does not try chapter 4 ahead.
  fixture.Go(Button::kDown);
  EXPECT_EQ(fixture.viewer->WhyNotImported(), BookViewer::NotImported::kTooLarge);
  fixture.Go(Button::kDown);
  EXPECT_EQ(fixture.Where(), "chapter 3 at 0+0") << fixture.AllLines();
  fixture.Wait(BookViewer::kImportAheadAfterUs);
  EXPECT_EQ(fixture.LinesThatBegin("book: chapter 4 has not been imported").size(), 0U) << fixture.AllLines();
}

// Failure after the finder has restarted must stop both the original turn and
// any queued work. The screen switcher must never give the desk to the library.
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
      // The menu needs the same buffers as the library it would open.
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
    fixture.importAhead = ImportReach::kRestOfBook;
    fixture.giveUpMemory = giveUp;
    fixture.EpubBook("book", "/books/book.epub", 2, 12, {0});
    fixture.Start();
    fixture.Settle();
    RestUntilImportingAhead(fixture);
    TickSlowly(fixture, 5);
    ASSERT_TRUE(fixture.viewer->ImportingAhead()) << fixture.AllLines();
    fixture.viewer->Sleep();
    fixture.Settle();
    EXPECT_EQ(fixture.viewer->CurrentState(), State::kAsleep);
    EXPECT_TRUE(fixture.Said("book: sleep abandons the import ahead")) << fixture.AllLines();
    EXPECT_EQ(fixture.viewer->ImportsAheadAbandoned(), 1U);
    EXPECT_EQ(fixture.StateOf("book", 1), ChapterState::kNotImported);
    EXPECT_EQ(fixture.storage.OpenCount(), 1);  // The bundle, read.
  }
}

TEST(BookViewer, SleepBetweenChaptersReleasesTheImporterWithoutAbandoningAChapter) {
  for (const bool giveUp : {false, true}) {
    Fixture fixture;
    fixture.importAhead = ImportReach::kRestOfBook;
    fixture.giveUpMemory = giveUp;
    fixture.EpubBook("book", "/books/book.epub", 3, 12, {0});
    fixture.Start();
    fixture.Settle();
    RestUntilImportingAhead(fixture);
    // The turn that commits chapter 2 ends before the viewer chooses chapter 3.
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
    // A first chapter, imported, and a second that is not, long enough that
    // its import takes many steps.
    fixture.EpubBook("book", "/books/book.epub", 2, 600, {0});
    fixture.Start();
    fixture.Settle();
    // Once the page's place is saved, the page rests: the device may sleep
    // lightly until the viewer begins to import ahead.
    fixture.Wait(BookViewer::kSaveAfterUs + 1000);
    ASSERT_FALSE(fixture.viewer->ImportingAhead());
    EXPECT_TRUE(fixture.viewer->Idle()) << "giveUp " << giveUp;
    // While the viewer imports ahead, it is not idle.
    RestUntilImportingAhead(fixture);
    ASSERT_TRUE(fixture.viewer->ImportingAhead()) << fixture.AllLines();
    EXPECT_FALSE(fixture.viewer->Idle()) << "giveUp " << giveUp;
    TickSlowly(fixture, 5);
    ASSERT_TRUE(fixture.viewer->ImportingAhead()) << fixture.AllLines();
    EXPECT_FALSE(fixture.viewer->Idle()) << "giveUp " << giveUp;
    // Once every chapter is imported, and without PSRAM the finder has opened
    // the chapter shown again, it is idle again.
    fixture.Settle();
    EXPECT_EQ(fixture.viewer->ChaptersImportedAhead(), 1U) << fixture.AllLines();
    EXPECT_TRUE(fixture.viewer->Idle()) << "giveUp " << giveUp;
  }
}

TEST(BookViewer, AbandonsAnImportAheadForAnotherBookChosenInTheMenu) {
  Fixture fixture;
  fixture.importAhead = ImportReach::kRestOfBook;
  // A book whose second chapter is long enough that the importer writes pages
  // of its segment before it commits it, and a book with every chapter
  // imported.
  fixture.EpubBook("a-book", "/books/a-book.epub", 2, 600, {0});
  fixture.EpubBook("b-book", "/books/b-book.epub", 2, 5, {0, 1});
  const std::size_t made = fixture.storage.Contents(Fixture::BundleOf("a-book")).size();
  fixture.Start();
  fixture.Settle();
  ASSERT_EQ(fixture.BookPlace(), 0U);
  RestUntilImportingAhead(fixture);
  TickUntilWritten(fixture, "a-book", made);
  ASSERT_GT(fixture.storage.Contents(Fixture::BundleOf("a-book")).size(), made);
  ASSERT_TRUE(fixture.viewer->ImportingAhead()) << fixture.AllLines();
  // The importer fits beside the viewer's memory, so the press that opens the
  // menu pauses the import, and opening the library abandons it.
  ASSERT_TRUE(fixture.Choose({"Books", "b-book"}));
  EXPECT_EQ(fixture.BookPlace(), 1U);
  EXPECT_EQ(CountSaid(fixture, "book: chapter 2: a press pauses its import ahead"), 1U) << fixture.AllLines();
  EXPECT_TRUE(fixture.Said("book: the library abandons the import ahead")) << fixture.AllLines();
  EXPECT_FALSE(fixture.viewer->ImportingAhead());
  EXPECT_EQ(fixture.viewer->ImportsAheadAbandoned(), 1U);
  EXPECT_EQ(fixture.viewer->ChaptersImportedAhead(), 0U);
  // The first book's bundle counts nothing that the importer wrote, and the
  // only file open is the other book's bundle.
  EXPECT_EQ(fixture.StateOf("a-book", 1), ChapterState::kNotImported);
  EXPECT_EQ(fixture.storage.OpenCount(), 1);
  EXPECT_FALSE(fixture.Said("could not")) << fixture.AllLines();
}

TEST(BookViewer, AbandonsAnImportAheadWhereAPressReachesAnotherChapterThatHasNotBeenImported) {
  Fixture fixture;
  fixture.importAhead = ImportReach::kRestOfBook;
  // Chapters long enough that the importer writes pages of the segment before
  // it commits the chapter, of which only the third is imported, where the
  // book was left.
  fixture.EpubBook("book", "/books/book.epub", 4, 600, {2});
  const std::size_t made = fixture.storage.Contents(Fixture::BundleOf("book")).size();
  SavedPlace place;
  bn::epub::PlaceTheBook(fixture.AboutOf("book"), place);
  place.chapter = 2;
  ASSERT_EQ(bn::core::MakeDirectories(fixture.storage, bn::reader::kPlaceFolder), bn::core::StorageStatus::kOk);
  bn::epub::PlaceFile file(fixture.storage);
  ASSERT_EQ(file.Write(Fixture::PlaceOf("book"), place), bn::epub::PlaceStatus::kOk);
  fixture.Start();
  fixture.Settle();
  ASSERT_EQ(fixture.Where(), "chapter 3 at 0+0") << fixture.AllLines();
  // The viewer imports chapter 4 ahead first.
  RestUntilImportingAhead(fixture);
  TickUntilWritten(fixture, "book", made);
  ASSERT_GT(fixture.storage.Contents(Fixture::BundleOf("book")).size(), made);
  ASSERT_TRUE(fixture.viewer->ImportingAhead()) << fixture.AllLines();
  // Up from the chapter's first page reaches chapter 2, which has not been
  // imported either. The viewer has one importer: it abandons the import
  // ahead, and imports chapter 2 at the press.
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
  // At the next rest, the viewer imports chapter 4 ahead again, from its
  // start, and then chapter 1.
  fixture.Wait(BookViewer::kImportAheadAfterUs);
  EXPECT_EQ(fixture.viewer->ChaptersImportedAhead(), 2U) << fixture.AllLines();
  EXPECT_EQ(fixture.StateOf("book", 3), ChapterState::kWhole);
  EXPECT_EQ(fixture.StateOf("book", 0), ChapterState::kWhole);
  EXPECT_FALSE(fixture.Said("could not")) << fixture.AllLines();
  EXPECT_EQ(fixture.storage.OpenCount(), 1);  // The bundle, read.
}

TEST(BookViewer, TurnsPagesWhileAPressPausesAnImportAheadThatHasWrittenPartOfTheChapter) {
  // The importer fits beside the viewer's memory, so a press pauses the import
  // ahead, and the finder reads the chapter shown through the file that the
  // importer writes the next chapter through. The pages are those that a
  // viewer shows of the same book imported at the press.
  std::array<std::vector<std::string>, 2> where;
  std::array<std::vector<std::vector<std::uint8_t>>, 2> glass;
  for (std::size_t run = 0; run < 2; ++run) {
    Fixture fixture;
    fixture.importAhead = run == 1 ? ImportReach::kRestOfBook : ImportReach::kNothing;
    fixture.drawAhead = true;
    // Chapters long enough that the importer writes pages of the segment
    // before it commits the chapter.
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
      TickUntilWritten(fixture, "book", made);
      ASSERT_GT(fixture.storage.Contents(Fixture::BundleOf("book")).size(), made);
      ASSERT_TRUE(fixture.viewer->ImportingAhead()) << fixture.AllLines();
    }
    for (const Button button : {Button::kDown, Button::kDown, Button::kUp}) {
      fixture.Go(button);
      keep();
    }
    if (run == 1) {
      // The viewer has the bundle open for update meanwhile, so the test cannot
      // open it to read the chapter's record.
      EXPECT_EQ(CountSaid(fixture, "book: chapter 2: a press pauses its import ahead"), 1U) << fixture.AllLines();
      EXPECT_TRUE(fixture.viewer->ImportingAhead());
      // At the next rest, the import goes on and commits the chapter.
      fixture.Wait(BookViewer::kImportAheadAfterUs);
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
    EXPECT_EQ(fixture.storage.OpenCount(), 1);  // The bundle, read.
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
  // Chapters of a page each, of which only the first is imported: the tour's
  // six pages forward reach each of them.
  touring.EpubBook("book", "/books/book.epub", 4, 5, {0});
  touring.Start();
  touring.Settle();
  ASSERT_TRUE(touring.viewer->TourDone()) << touring.AllLines();
  // The tour waits for no rest before an import ahead, and requests the next
  // page only once the import is over: the viewer imports every chapter
  // before the tour's first page turn, with the EPUB opened once.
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
