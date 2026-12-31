#include "books/shelf_importer.h"

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <expected>
#include <string>
#include <string_view>
#include <vector>

#include "books/book_importer.h"
#include "books/book_shelf.h"
#include "books/card_paths.h"
#include "books/contents_places.h"
#include "books/foreground_import.h"
#include "books/import_ahead.h"
#include "books/pagination_key.h"
#include "books/wanted_start.h"
#include "clock_fakes.h"
#include "core/storage.h"
#include "core/trace_stream.h"
#include "epub/bundle.h"
#include "epub/memory_budget.h"
#include "layout/chapter_lines.h"
#include "storage_fakes.h"
#include "stream_fakes.h"
#include "test_books.h"
#include "trace_fakes.h"

namespace {

using bn::epub::ChapterState;
using bn::reader::BookShelf;
using bn::reader::ForegroundImport;
using bn::reader::ImportAhead;
using bn::reader::ShelfImporter;
using bn::test::SteppingClock;
using Work = ImportAhead::Work;
using Response = ImportAhead::Response;
using Destination = ImportAhead::Destination;
using Finish = ImportAhead::Finish;
using NotImported = ShelfImporter::NotImported;
using Result = ShelfImporter::Result;

constexpr std::string_view kEpub = "/books/book.epub";

std::string BundleOf(std::string_view epub) {
  return std::string(bn::reader::kBundleFolder) + "/" + bn::reader::BundleName(epub);
}

// How many lines of ten bytes a chapter needs so that its first page is
// imported by itself.
constexpr std::size_t kLongChapter = 5000;

// A card with a book of `chapters` chapters of `lines` lines each in /books, a
// shelf over it, and the shelf importer.
struct Fixture {
  explicit Fixture(std::size_t chapters = 3, std::size_t lines = 5) {
    EXPECT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
    EXPECT_EQ(storage.MakeDirectory("/books"), bn::core::StorageStatus::kOk);
    storage.Put(std::string(kEpub), bn::test::Epub(bn::test::BookOfChapters(chapters, lines)));
  }

  // Has the book importer make the book's bundle, with none of its chapters
  // imported.
  void MakeBundle() {
    ASSERT_EQ(bn::core::MakeDirectories(storage, bn::reader::kBundleFolder), bn::core::StorageStatus::kOk);
    bn::reader::BookImporter maker(storage, bn::epub::kBudgetWithoutPsram);
    ASSERT_TRUE(maker.OpenBook(kEpub));
    while (maker.Step()) {
    }
    ASSERT_TRUE(maker.BeginBundle(BundleOf(kEpub), 0, "a test"));
    while (maker.Step()) {
    }
    ASSERT_EQ(maker.CurrentState(), bn::reader::BookImporter::State::kBookOpen);
  }

  // Has the shelf open the book, and returns whether it opened.
  bool Open() {
    if (!shelf.BeginOpen("book.epub").empty()) {
      return false;
    }
    while (shelf.OpenStep()) {
    }
    return shelf.Opened();
  }

  // Has the shelf open the bundle again, and returns whether it opened.
  bool Reopen() {
    if (!shelf.BeginReopen().empty()) {
      return false;
    }
    while (shelf.OpenStep()) {
    }
    return shelf.Opened();
  }

  // Steps the importer until a step comes to something more than kWorking.
  Result Run() {
    for (int step = 0; step < 1'000'000; ++step) {
      const Result result = importer.Step();
      if (result != Result::kWorking) {
        return result;
      }
    }
    return Result::kWorking;
  }

  // Imports `start` of a chapter, or all of it, and ends the import. Returns
  // whether it was imported.
  bool Import(std::size_t chapter, const bn::reader::WantedStart& start = {}) {
    importer.BeginChapter(chapter, clock.NowUs(), start);
    if (!importer.Allocate()) {
      return false;
    }
    Result result = Run();
    if (result == Result::kLending) {
      result = Run();
    }
    return !importer.End() && result == Result::kDone;
  }

  // What the shelf's bundle records of chapter `chapter`, as the shelf reads
  // it.
  ChapterState StateOf(std::size_t chapter) {
    const std::expected<bn::epub::BundleChapter, bn::epub::BundleStatus> record = shelf.Bundle().ReadChapter(chapter);
    EXPECT_TRUE(record.has_value());
    return record.value_or(bn::epub::BundleChapter{}).state;
  }

  // How many lines that the importer logged hold `text`.
  std::size_t Said(std::string_view text) const {
    std::size_t count = 0;
    for (const bn::test::StreamItem& item : bn::test::ParseStream(sink.received)) {
      if (item.isFrame && item.type == bn::core::FrameType::kText && item.Text().find(text) != std::string::npos) {
        ++count;
      }
    }
    return count;
  }

  bn::test::FakeStorage storage;
  SteppingClock clock;
  bn::test::TraceFixture<64> trace;
  bn::test::FakeSink sink;
  bn::core::TraceStream stream{trace.tracer, sink};
  BookShelf shelf{storage, clock, stream};
  ShelfImporter importer{storage, clock, stream, shelf, bn::epub::kBudgetWithoutPsram};
};

TEST(ContentsPlaces, SeparatesGroupsDocumentsAndLayoutsAndIgnoresIncompleteWrites) {
  Fixture fixture;
  fixture.MakeBundle();
  ASSERT_TRUE(fixture.Open());
  using bn::reader::ContentsPlaces;
  constexpr bn::layout::ChapterPlace kPlace{.block = 3, .into = 5};
  constexpr bn::reader::PaginationKey kKey{.layout = 11, .chapter = 7};
  constexpr std::uint32_t kIdentity = 99;
  {
    ContentsPlaces write(fixture.storage, fixture.shelf, true);
    EXPECT_TRUE(write.More(41));
    EXPECT_TRUE(write.More(41));
    ASSERT_FALSE(write.More(41));
    write.Keep(kIdentity, kPlace);
    write.KeepRank(kPlace, kKey, 1200, 17);
    EXPECT_TRUE(write.More(0));
    ASSERT_FALSE(write.More(0));
    write.Keep(kIdentity, kPlace);
    // Abandon the last group before its flush.
  }
  {
    ContentsPlaces read(fixture.storage, fixture.shelf, false);
    ASSERT_FALSE(read.More(0));
    EXPECT_FALSE(read.Place(kIdentity, 5));
    ASSERT_FALSE(read.More(41));
    EXPECT_EQ(read.Place(kIdentity, 5), kPlace);
    EXPECT_FALSE(read.Place(kIdentity, 3));
    EXPECT_FALSE(read.Place(kIdentity + 1, 5));
    EXPECT_EQ(read.Rank(kPlace, kKey, 1200), 17U);
    EXPECT_FALSE(read.Rank(kPlace, kKey, 1201));
    EXPECT_FALSE(read.Rank(kPlace, {.layout = 12, .chapter = 7}, 1200));
    EXPECT_FALSE(read.Rank(kPlace, {.layout = 11, .chapter = 6}, 1200));
    EXPECT_FALSE(read.Rank({.block = 3, .into = 4}, kKey, 1200));
    ASSERT_FALSE(read.More(40));
    EXPECT_FALSE(read.Place(kIdentity, 5));
  }
  auto& bytes = fixture.storage.entries.at(fixture.shelf.BundlePath() + ".toc").data;
  ASSERT_EQ(bytes.size(), 3U * 512);
  bytes.resize(bytes.size() - 1);
  ContentsPlaces read(fixture.storage, fixture.shelf, false);
  ASSERT_FALSE(read.More(41));
  EXPECT_FALSE(read.Place(kIdentity, 5));
  EXPECT_FALSE(read.Rank(kPlace, kKey, 1200));
}

TEST(ContentsPlaces, HasNoRowWhereTheCardCannotExtendTheFile) {
  Fixture fixture;
  fixture.MakeBundle();
  ASSERT_TRUE(fixture.Open());
  bn::reader::ContentsPlaces write(fixture.storage, fixture.shelf, true);
  EXPECT_TRUE(write.More(41));
  fixture.storage.failWrites = bn::core::StorageStatus::kNoSpace;
  EXPECT_FALSE(write.More(41));
  fixture.storage.failWrites = bn::core::StorageStatus::kOk;
  EXPECT_FALSE(write.More(41));
  write.Keep(99, {.block = 3});
  write.Flush();
  EXPECT_EQ(fixture.storage.entries.at(fixture.shelf.BundlePath() + ".toc").data.size(), 512U);
}

TEST(ForegroundImport, CancelDuringRecoveryStillReopensAfterAFailedCommit) {
  using Step = ForegroundImport::Work;
  Fixture fixture;
  fixture.MakeBundle();
  ASSERT_TRUE(fixture.Open());
  ForegroundImport run(fixture.shelf, fixture.importer);
  run.BeginChapter(1, fixture.clock.NowUs());
  ASSERT_TRUE(fixture.importer.Allocate());
  for (int turn = 0; turn < 100000 && !fixture.importer.Committing(); ++turn) {
    const Step work = run.Step();
    ASSERT_TRUE(work == Step::kMore || work == Step::kLend);
  }
  ASSERT_TRUE(fixture.importer.Committing());
  fixture.storage.failSyncs = true;
  auto result = Step::kMore;
  for (int turn = 0; turn < 10000 && result == Step::kMore; ++turn) {
    result = run.Step();
  }
  fixture.storage.failSyncs = false;
  ASSERT_EQ(result, Step::kEnd);
  ASSERT_TRUE(run.Failed());
  ASSERT_EQ(run.End([] { return true; }), Step::kMore);
  EXPECT_EQ(run.Cancel(), Step::kMore);
  EXPECT_TRUE(run.Canceled());
  EXPECT_FALSE(run.NoteDue(fixture.clock.NowUs(), 0));
  result = Step::kMore;
  for (int turn = 0; turn < 10000 && result == Step::kMore; ++turn) {
    result = run.Step();
  }
  EXPECT_EQ(result, Step::kReady);
  EXPECT_TRUE(fixture.shelf.Opened());
  EXPECT_TRUE(run.Canceled());
  EXPECT_EQ(fixture.storage.OpenCount(), 1);
}

TEST(ForegroundImport, ReleasesTheImporterBeforeRestoringPagesOnCancellation) {
  using Step = ForegroundImport::Work;
  Fixture fixture;
  fixture.MakeBundle();
  ASSERT_TRUE(fixture.Open());
  ForegroundImport run(fixture.shelf, fixture.importer);
  run.BeginChapter(1, 100);
  EXPECT_FALSE(run.NoteDue(109, 10));
  EXPECT_TRUE(run.NoteDue(110, 10));
  run.NoteDrawn();
  EXPECT_FALSE(run.NoteDue(111, 10));
  ASSERT_TRUE(fixture.importer.Allocate());
  ASSERT_EQ(fixture.Run(), Result::kLending);
  ASSERT_EQ(run.Cancel(), Step::kEnd);
  EXPECT_EQ(run.End([&fixture] {
    EXPECT_EQ(fixture.storage.OpenCount(), 1);
    return false;
  }),
            Step::kNoMemory);
  EXPECT_EQ(fixture.StateOf(1), ChapterState::kNotImported);
}

// Use the shelf and importer above without a viewer, page finder or panel.
TEST(ImportAhead, PausesThenHandsTheSameChapterToTheForeground) {
  Fixture fixture;
  fixture.MakeBundle();
  ASSERT_TRUE(fixture.Open());
  ASSERT_TRUE(fixture.Import(0));
  ImportAhead run(fixture.shelf, fixture.importer, fixture.clock, fixture.stream, ImportAhead::Reach::kRestOfBook);
  ASSERT_EQ(run.Step(0, false, fixture.clock.NowUs() + 10000), Work::kAllocate);
  ASSERT_TRUE(fixture.importer.Allocate());
  ASSERT_EQ(fixture.importer.Chapter(), 1U);
  EXPECT_EQ(run.Press(0, Destination::kOther, false), Response::kPass);
  EXPECT_TRUE(run.InChapter());
  EXPECT_EQ(run.Press(0, Destination::kKeptPage, true), Response::kShowKept);
  EXPECT_EQ(run.Press(0, Destination::kNextChapter, true), Response::kContinue);
  run.HandOver();
  EXPECT_FALSE(run.Active());
  ASSERT_EQ(fixture.Run(), Result::kLending);
  ASSERT_EQ(fixture.Run(), Result::kDone);
  EXPECT_FALSE(fixture.importer.End());
  EXPECT_EQ(fixture.StateOf(1), ChapterState::kWhole);
  EXPECT_EQ(run.Imported(), 0U);
  EXPECT_EQ(run.Abandoned(), 0U);
}

TEST(ImportAhead, ImportsTheRestOfTheChapterShownFirstAndEndsTheRunAfterIt) {
  Fixture fixture(3, kLongChapter);
  fixture.MakeBundle();
  ASSERT_TRUE(fixture.Open());
  ASSERT_TRUE(fixture.Import(1, {.characters = 100, .id = {}}));
  ASSERT_EQ(fixture.StateOf(1), ChapterState::kStarted);
  ImportAhead run(fixture.shelf, fixture.importer, fixture.clock, fixture.stream, ImportAhead::Reach::kRestOfBook);
  ASSERT_EQ(run.Step(1, false, 0), Work::kAllocate);
  ASSERT_TRUE(fixture.importer.Allocate());
  EXPECT_TRUE(run.ForRestOf(1));
  EXPECT_FALSE(run.ForRestOf(2));
  // With the page memory on loan, Down past the pages that the viewer kept
  // waits for the chapter. No other press does.
  EXPECT_EQ(run.Press(1, Destination::kNextPage, true), Response::kContinue);
  EXPECT_EQ(run.Press(1, Destination::kOther, true), Response::kRelease);
  EXPECT_EQ(run.Press(1, Destination::kNextPage, false), Response::kPass);
  // The viewer has its memory back for the pages of the chapter before the run
  // goes on with the next.
  auto work = Work::kMore;
  for (int turn = 0; turn < 100000 && work == Work::kMore; ++turn) {
    work = run.Step(1, false, fixture.clock.NowUs() + 1000);
  }
  ASSERT_EQ(work, Work::kEnd);
  EXPECT_TRUE(run.ForRestOf(1));
  EXPECT_EQ(run.End(false, [] { return true; }), Finish::kReady);
  EXPECT_FALSE(run.ForRestOf(1));
  EXPECT_EQ(fixture.StateOf(1), ChapterState::kWhole);
  EXPECT_EQ(fixture.StateOf(2), ChapterState::kNotImported);
  EXPECT_EQ(run.Imported(), 1U);
  ASSERT_EQ(run.Step(1, false, fixture.clock.NowUs() + 1000), Work::kAllocate);
  EXPECT_EQ(fixture.importer.Chapter(), 2U);
  EXPECT_FALSE(run.ForRestOf(2));
  // The page after this one, in the chapter shown, needs nothing of chapter 3.
  ASSERT_TRUE(fixture.importer.Allocate());
  EXPECT_EQ(run.Press(1, Destination::kNextPage, true), Response::kRelease);
}

TEST(ImportAhead, ReleasesBetweenChaptersWithoutAbandoningOne) {
  Fixture fixture;
  fixture.MakeBundle();
  ASSERT_TRUE(fixture.Open());
  ImportAhead run(fixture.shelf, fixture.importer, fixture.clock, fixture.stream, ImportAhead::Reach::kRestOfBook);
  ASSERT_EQ(run.Step(0, false, 0), Work::kAllocate);
  ASSERT_TRUE(fixture.importer.Allocate());
  ASSERT_EQ(run.Step(0, false, fixture.clock.NowUs() + 10000000), Work::kMore);
  ASSERT_EQ(run.Imported(), 1U);
  EXPECT_TRUE(run.Active());
  EXPECT_FALSE(run.InChapter());
  EXPECT_EQ(run.Press(0, Destination::kOther, true), Response::kRelease);
  EXPECT_EQ(run.End(true, [] { return true; }), Finish::kReady);
  EXPECT_EQ(run.Abandoned(), 0U);
  EXPECT_EQ(fixture.storage.OpenCount(), 1);
}

TEST(ImportAhead, WaitsThroughCommitAndRecovery) {
  Fixture fixture;
  fixture.MakeBundle();
  ASSERT_TRUE(fixture.Open());
  ImportAhead run(fixture.shelf, fixture.importer, fixture.clock, fixture.stream, ImportAhead::Reach::kRestOfBook);
  ASSERT_EQ(run.Step(0, false, 0), Work::kAllocate);
  ASSERT_TRUE(fixture.importer.Allocate());
  for (int turn = 0; turn < 100000 && !run.HoldsBundle(); ++turn) {
    ASSERT_EQ(run.Step(0, false, 0), Work::kMore);
  }
  ASSERT_TRUE(run.HoldsBundle());
  EXPECT_EQ(run.Press(0, Destination::kNextChapter, true), Response::kWait);
  fixture.storage.failSyncs = true;
  ASSERT_EQ(run.Step(0, false, fixture.clock.NowUs() + 10000000), Work::kEnd);
  fixture.storage.failSyncs = false;
  ASSERT_EQ(run.End(false, [] { return true; }), Finish::kReopen);
  ASSERT_TRUE(run.Reopen().empty());
  EXPECT_EQ(run.Press(0, Destination::kOther, false), Response::kWait);
  EXPECT_EQ(run.Step(0, false, fixture.clock.NowUs() + 10000000), Work::kReopened);
  EXPECT_FALSE(run.HoldsBundle());
  EXPECT_EQ(run.Abandoned(), 0U);
}

TEST(ImportAhead, ReportsFailedPageRestorationAfterReleasingTheImporter) {
  Fixture fixture;
  fixture.MakeBundle();
  ASSERT_TRUE(fixture.Open());
  ImportAhead run(fixture.shelf, fixture.importer, fixture.clock, fixture.stream, ImportAhead::Reach::kRestOfBook);
  ASSERT_EQ(run.Step(0, false, 0), Work::kAllocate);
  ASSERT_TRUE(fixture.importer.Allocate());
  ASSERT_EQ(fixture.Run(), Result::kLending);
  EXPECT_EQ(run.Press(0, Destination::kOther, true), Response::kRelease);
  const auto restored = [&fixture] {
    EXPECT_EQ(fixture.storage.OpenCount(), 1);
    return false;
  };
  EXPECT_EQ(run.End(true, restored), Finish::kNoMemory);
  EXPECT_FALSE(run.Active());
  EXPECT_EQ(run.Abandoned(), 1U);
}

TEST(ShelfImporter, ImportsAChapterIntoTheShelfsBundleAndGivesTheShelfItsFileBack) {
  Fixture fixture;
  fixture.MakeBundle();
  ASSERT_TRUE(fixture.Open());
  ASSERT_EQ(fixture.StateOf(1), ChapterState::kNotImported);

  fixture.importer.BeginChapter(1, fixture.clock.NowUs());
  // A chapter's import needs the importer from its first step.
  EXPECT_EQ(fixture.importer.Step(), Result::kNeedsImporter);
  ASSERT_TRUE(fixture.importer.Allocate());
  // The importer opens the EPUB, then says that the shelf lends it the file
  // at the next step.
  ASSERT_EQ(fixture.Run(), Result::kLending);
  EXPECT_EQ(fixture.Said("book: chapter 2: the viewer imports it from /books/book.epub"), 1U);
  ASSERT_EQ(fixture.Run(), Result::kDone);
  EXPECT_EQ(fixture.Said("book: chapter 2 imported in "), 1U);
  EXPECT_EQ(fixture.importer.ChaptersImported(), 1U);

  // The bundle is as the shelf read it, with the chapter committed: the shelf
  // reads it as before, through its own file, which it keeps open.
  EXPECT_FALSE(fixture.importer.End());
  EXPECT_EQ(fixture.StateOf(1), ChapterState::kWhole);
  EXPECT_EQ(fixture.StateOf(0), ChapterState::kNotImported);
  EXPECT_EQ(fixture.storage.OpenCount(), 1);
  EXPECT_EQ(fixture.Said("could not"), 0U);
}

TEST(ShelfImporter, ImportsTheStartOfALongChapterAndThenAllOfIt) {
  Fixture fixture(2, kLongChapter);
  fixture.MakeBundle();
  ASSERT_TRUE(fixture.Open());
  ASSERT_TRUE(fixture.Import(0, {.characters = 100, .id = {}}));
  EXPECT_EQ(fixture.StateOf(0), ChapterState::kStarted);
  EXPECT_EQ(fixture.Said("book: chapter 1: its start imported in "), 1U);
  EXPECT_EQ(fixture.Said("book: chapter 1 imported in "), 0U);
  EXPECT_EQ(fixture.importer.ChaptersStarted(), 1U);
  EXPECT_EQ(fixture.importer.ChaptersImported(), 0U);
  EXPECT_EQ(fixture.shelf.Bundle().Totals().notImported, 2U);
  std::expected<bn::epub::BundleChapter, bn::epub::BundleStatus> record = fixture.shelf.Bundle().ReadChapter(0);
  ASSERT_TRUE(record.has_value());
  EXPECT_EQ(record->blocks, 50U);

  // The chapter has no id by that name, so the importer imports all of it, as
  // where the caller asks for no start.
  for (const bn::reader::WantedStart& start :
       {bn::reader::WantedStart{.characters = 100, .id = "nowhere"}, bn::reader::WantedStart{}}) {
    ASSERT_TRUE(fixture.Import(0, start));
    record = fixture.shelf.Bundle().ReadChapter(0);
    ASSERT_TRUE(record.has_value());
    EXPECT_EQ(record->state, ChapterState::kWhole);
    EXPECT_EQ(record->blocks, kLongChapter);
  }
  EXPECT_EQ(fixture.importer.ChaptersImported(), 2U);
}

TEST(ShelfImporter, SavesNoPlacesOfContentsEntriesForAChaptersStart) {
  Fixture fixture;
  std::vector<bn::test::BookFile> files = bn::test::BookOfChapters(1, kLongChapter);
  bn::test::AddContents(files, {{.label = "a part", .target = "text/c0.xhtml#part"}});
  for (bn::test::BookFile& file : files) {
    if (file.name == "OPS/text/c0.xhtml") {
      file.contents.replace(file.contents.find("<p>"), 3, "<p id=\"part\">");
    }
  }
  fixture.storage.Put(std::string(kEpub), bn::test::Epub(files));
  fixture.MakeBundle();
  ASSERT_TRUE(fixture.Open());
  const std::string places = fixture.shelf.BundlePath() + ".toc";
  ASSERT_TRUE(fixture.Import(0, {.characters = 100, .id = {}}));
  ASSERT_EQ(fixture.StateOf(0), ChapterState::kStarted);
  EXPECT_FALSE(fixture.storage.entries.contains(places));
  ASSERT_TRUE(fixture.Import(0));
  EXPECT_TRUE(fixture.storage.entries.contains(places));
}

TEST(ShelfImporter, StopsAnImportOfAWholeChapterAfterItsStartWhereThatIsEnoughNow) {
  Fixture fixture(2, kLongChapter);
  fixture.MakeBundle();
  ASSERT_TRUE(fixture.Open());
  fixture.importer.BeginChapter(1, fixture.clock.NowUs());
  ASSERT_TRUE(fixture.importer.Allocate());
  ASSERT_EQ(fixture.Run(), Result::kLending);
  for (int step = 0; step < 20; ++step) {
    ASSERT_EQ(fixture.importer.Step(), Result::kWorking);
  }
  // An id may be in what the importer has passed.
  fixture.importer.StopAfter({.characters = 100, .id = "p"});
  fixture.importer.StopAfter({.characters = 100, .id = {}});
  ASSERT_EQ(fixture.Run(), Result::kDone);
  EXPECT_FALSE(fixture.importer.End());
  EXPECT_EQ(fixture.StateOf(1), ChapterState::kStarted);
}

TEST(ShelfImporter, ImportsTheStartAgainWhereTheCardFailsOneReadOfTheEpub) {
  int again = 0;
  for (int after = 0; after < 20; ++after) {
    Fixture fixture(1, kLongChapter);
    fixture.MakeBundle();
    ASSERT_TRUE(fixture.Open());
    fixture.importer.BeginChapter(0, fixture.clock.NowUs(), {.characters = 100, .id = {}});
    ASSERT_TRUE(fixture.importer.Allocate());
    ASSERT_EQ(fixture.Run(), Result::kLending);
    fixture.storage.failReadAfter = after;
    const Result result = fixture.Run();
    if (fixture.Said("book: chapter 1: the card failed a read, and the importer began the chapter again") == 0) {
      continue;  // Another read failed, or none.
    }
    ++again;
    EXPECT_EQ(result, Result::kDone) << after;
    EXPECT_FALSE(fixture.importer.End());
    EXPECT_EQ(fixture.StateOf(0), ChapterState::kStarted) << after;
  }
  EXPECT_GE(again, 1);
}

TEST(ShelfImporter, ImportsARunOfChaptersWithTheEpubOpenedOnce) {
  Fixture fixture(4);
  fixture.MakeBundle();
  ASSERT_TRUE(fixture.Open());
  // Nothing to follow on from yet.
  EXPECT_FALSE(fixture.importer.ImportNext(1, fixture.clock.NowUs()));

  fixture.importer.BeginChapter(1, fixture.clock.NowUs());
  ASSERT_TRUE(fixture.importer.Allocate());
  ASSERT_EQ(fixture.Run(), Result::kLending);
  ASSERT_EQ(fixture.Run(), Result::kDone);
  for (const std::size_t chapter : {std::size_t{2}, std::size_t{3}, std::size_t{0}}) {
    ASSERT_TRUE(fixture.importer.ImportNext(chapter, fixture.clock.NowUs()));
    ASSERT_EQ(fixture.Run(), Result::kDone) << "chapter " << chapter;
    // Between two chapters, the shelf reads the bundle through the file that
    // it has lent.
    EXPECT_EQ(fixture.StateOf(chapter), ChapterState::kWhole) << "chapter " << chapter;
  }
  EXPECT_EQ(fixture.importer.ChaptersImported(), 4U);
  EXPECT_FALSE(fixture.importer.End());
  for (std::size_t chapter = 0; chapter < 4; ++chapter) {
    EXPECT_EQ(fixture.StateOf(chapter), ChapterState::kWhole) << "chapter " << chapter;
  }
  // The importer opened the EPUB, and read its package, once.
  EXPECT_EQ(fixture.Said(": the viewer imports it from "), 1U);
  EXPECT_EQ(fixture.Said(" imported in "), 4U);
  // After End(), nothing follows on.
  EXPECT_FALSE(fixture.importer.ImportNext(1, fixture.clock.NowUs()));
}

TEST(ShelfImporter, GivesTheShelfItsFileBackWhereAnImportIsAbandonedBeforeItsCommit) {
  // Chapters long enough that the importer writes pages of the segment before
  // it commits the chapter.
  Fixture fixture(2, 600);
  fixture.MakeBundle();
  ASSERT_TRUE(fixture.Open());
  const std::string bundle = BundleOf(kEpub);
  const std::size_t made = fixture.storage.Contents(bundle).size();
  fixture.importer.BeginChapter(1, fixture.clock.NowUs());
  ASSERT_TRUE(fixture.importer.Allocate());
  ASSERT_EQ(fixture.Run(), Result::kLending);
  // The shelf lends the file, and the importer imports part of the chapter.
  for (int step = 0; step < 100000 && fixture.storage.Contents(bundle).size() == made; ++step) {
    ASSERT_EQ(fixture.importer.Step(), Result::kWorking);
  }
  ASSERT_GT(fixture.storage.Contents(bundle).size(), made);
  ASSERT_FALSE(fixture.importer.Committing());

  // The bundle counts nothing that the importer wrote: the shelf reads it as
  // before, through its own file.
  EXPECT_FALSE(fixture.importer.End());
  EXPECT_TRUE(fixture.shelf.Bundle().IsOpen());
  EXPECT_EQ(fixture.StateOf(1), ChapterState::kNotImported);
  EXPECT_EQ(fixture.StateOf(0), ChapterState::kNotImported);
  EXPECT_EQ(fixture.storage.OpenCount(), 1);
  EXPECT_EQ(fixture.importer.ChaptersImported(), 0U);

  // The chapter can be imported again.
  fixture.importer.BeginChapter(1, fixture.clock.NowUs());
  ASSERT_TRUE(fixture.importer.Allocate());
  ASSERT_EQ(fixture.Run(), Result::kLending);
  ASSERT_EQ(fixture.Run(), Result::kDone);
  EXPECT_FALSE(fixture.importer.End());
  EXPECT_EQ(fixture.StateOf(1), ChapterState::kWhole);
}

TEST(ShelfImporter, HasTheShelfOpenTheBundleAgainWhereACommitIsAbandonedPartway) {
  Fixture fixture;
  fixture.MakeBundle();
  ASSERT_TRUE(fixture.Open());
  fixture.importer.BeginChapter(1, fixture.clock.NowUs());
  ASSERT_TRUE(fixture.importer.Allocate());
  ASSERT_EQ(fixture.Run(), Result::kLending);
  for (int step = 0; step < 100000 && !fixture.importer.Committing(); ++step) {
    ASSERT_EQ(fixture.importer.Step(), Result::kWorking);
  }
  ASSERT_TRUE(fixture.importer.Committing());
  // Nothing else may read the bundle during the commit.
  ASSERT_EQ(fixture.importer.Step(), Result::kWorking);
  ASSERT_TRUE(fixture.importer.Committing());
  EXPECT_EQ(fixture.shelf.Bundle().ReadChapter(0), std::unexpected(bn::epub::BundleStatus::kMisused));

  // The bundle may be in the middle of a commit: the shelf closes it, and opens
  // it again, which finds the chapter committed or not.
  EXPECT_TRUE(fixture.importer.End());
  EXPECT_FALSE(fixture.shelf.Bundle().IsOpen());
  ASSERT_TRUE(fixture.Reopen());
  const ChapterState state = fixture.StateOf(1);
  EXPECT_TRUE(state == ChapterState::kNotImported || state == ChapterState::kWhole)
      << bn::epub::ChapterStateName(state);
  EXPECT_EQ(fixture.StateOf(0), ChapterState::kNotImported);
  EXPECT_EQ(fixture.importer.ChaptersImported(), 0U);
}

TEST(ShelfImporter, FailsForAnEpubThatHasGoneAndLeavesTheShelfsBundleAsItWas) {
  Fixture fixture;
  fixture.MakeBundle();
  ASSERT_TRUE(fixture.Open());
  ASSERT_EQ(fixture.storage.Remove(kEpub), bn::core::StorageStatus::kOk);
  fixture.importer.BeginChapter(1, fixture.clock.NowUs());
  ASSERT_TRUE(fixture.importer.Allocate());
  EXPECT_EQ(fixture.Run(), Result::kFailed);
  EXPECT_EQ(fixture.importer.Step(), Result::kFailed);
  EXPECT_EQ(fixture.importer.Why(), NotImported::kNoEpub);
  EXPECT_EQ(fixture.Said("book: chapter 2: the viewer could not import it (its EPUB is not on the card)"), 1U);
  // The shelf never lent the file.
  EXPECT_FALSE(fixture.importer.End());
  EXPECT_EQ(fixture.StateOf(1), ChapterState::kNotImported);
}

TEST(ShelfImporter, FailsForTheCardWhereItFailsAReadOfTheEpubAsTheImporterOpensIt) {
  int failed = 0;
  for (int after = 0; after < 1000; ++after) {
    Fixture fixture;
    fixture.MakeBundle();
    ASSERT_TRUE(fixture.Open());
    fixture.importer.BeginChapter(1, fixture.clock.NowUs());
    ASSERT_TRUE(fixture.importer.Allocate());
    fixture.storage.failReadAfter = after;
    // Until the shelf lends its file, all that the importer reads is the EPUB.
    const Result result = fixture.Run();
    fixture.storage.failReadAfter = -1;
    if (fixture.storage.readsFailed == 0) {
      ASSERT_EQ(result, Result::kLending);
      break;  // Opening the EPUB makes no more reads than `after`.
    }
    if (result == Result::kFailed) {
      ++failed;
      EXPECT_EQ(fixture.importer.Why(), NotImported::kCardFailed) << "read " << after;
      EXPECT_EQ(
          fixture.Said("book: chapter 2: the viewer could not import it (the card failed to read the book: failed)"),
          1U)
          << "read " << after;
    }
    EXPECT_FALSE(fixture.importer.End()) << "read " << after;
  }
  EXPECT_GE(failed, 1);
}

TEST(ShelfImporter, FailsForTheCardWhereThereIsNoneToLookForTheEpubOn) {
  Fixture fixture;
  fixture.MakeBundle();
  ASSERT_TRUE(fixture.Open());
  fixture.importer.BeginChapter(1, fixture.clock.NowUs());
  ASSERT_TRUE(fixture.importer.Allocate());
  fixture.storage.TakeOut();
  EXPECT_EQ(fixture.Run(), Result::kFailed);
  EXPECT_EQ(fixture.importer.Why(), NotImported::kCardFailed);
  EXPECT_EQ(fixture.Said("book: chapter 2: the viewer could not import it (the card failed to read the book)"), 1U);
}

TEST(ShelfImporter, FailsForTheCardWhereThereIsNoneToMakeTheBundleOn) {
  Fixture fixture;
  ASSERT_FALSE(fixture.Open());
  ASSERT_EQ(fixture.shelf.ToBeMade(), BookShelf::Remake::kNoBundle);
  fixture.importer.BeginBundle("a test", fixture.clock.NowUs());
  fixture.storage.TakeOut();
  EXPECT_EQ(fixture.importer.Step(), Result::kFailed);
  EXPECT_EQ(fixture.importer.Why(), NotImported::kCardFailed);
}

TEST(ShelfImporter, FailsForTheEpubWhereTheFileAtItsPathIsAnotherOfTheSameLength) {
  Fixture fixture;
  fixture.MakeBundle();
  ASSERT_TRUE(fixture.Open());
  const std::size_t bytes = fixture.storage.Contents(std::string(kEpub)).size();
  fixture.storage.Put(std::string(kEpub), std::vector<std::uint8_t>(bytes, std::uint8_t{0x20}));
  fixture.importer.BeginChapter(1, fixture.clock.NowUs());
  ASSERT_TRUE(fixture.importer.Allocate());
  EXPECT_EQ(fixture.Run(), Result::kFailed);
  EXPECT_EQ(fixture.importer.Why(), NotImported::kNoEpub);
}

TEST(ShelfImporter, FailsForTheCallersOwnReason) {
  Fixture fixture;
  fixture.MakeBundle();
  ASSERT_TRUE(fixture.Open());
  fixture.importer.BeginChapter(2, fixture.clock.NowUs());
  fixture.importer.Fail(NotImported::kNoMemory);
  EXPECT_EQ(fixture.importer.Step(), Result::kFailed);
  EXPECT_EQ(fixture.importer.Why(), NotImported::kNoMemory);
  EXPECT_EQ(fixture.Said("book: chapter 3: the viewer could not import it (no memory for the importer)"), 1U);
  EXPECT_FALSE(fixture.importer.End());
}

TEST(ShelfImporter, MakesTheBundleOfABookThatHasNoneOnceTheCallerAllocatesTheImporter) {
  Fixture fixture;
  ASSERT_FALSE(fixture.Open());
  ASSERT_EQ(fixture.shelf.ToBeMade(), BookShelf::Remake::kNoBundle);

  fixture.importer.BeginBundle("a test", fixture.clock.NowUs());
  // The importer finds the EPUB first, and needs the importer to open it.
  EXPECT_EQ(fixture.importer.Step(), Result::kNeedsImporter);
  EXPECT_EQ(fixture.Said("book: book.epub: the viewer makes its bundle from /books/book.epub"), 1U);
  EXPECT_EQ(fixture.importer.Step(), Result::kNeedsImporter);
  ASSERT_TRUE(fixture.importer.Allocate());
  ASSERT_EQ(fixture.Run(), Result::kDone);
  EXPECT_EQ(fixture.importer.BooksMade(), 1U);
  EXPECT_EQ(fixture.Said("book: book.epub: its bundle made in "), 1U);
  EXPECT_FALSE(fixture.importer.End());

  // The shelf opens the book from the bundle made, with none of its chapters
  // imported.
  ASSERT_TRUE(fixture.Open());
  EXPECT_EQ(fixture.shelf.Chapters(), 3U);
  EXPECT_EQ(fixture.StateOf(0), ChapterState::kNotImported);
}

TEST(ShelfImporter, RemovesABundleThatItBeganToMakeAndDidNotFinish) {
  Fixture fixture;
  ASSERT_FALSE(fixture.Open());
  fixture.importer.BeginBundle("a test", fixture.clock.NowUs());
  ASSERT_EQ(fixture.importer.Step(), Result::kNeedsImporter);
  ASSERT_TRUE(fixture.importer.Allocate());
  const std::string bundle = BundleOf(kEpub);
  // Until the importer has begun the bundle.
  for (int step = 0; step < 1'000'000 && !fixture.storage.Has(bundle); ++step) {
    ASSERT_EQ(fixture.importer.Step(), Result::kWorking);
  }
  ASSERT_TRUE(fixture.storage.Has(bundle));

  EXPECT_FALSE(fixture.importer.End());
  EXPECT_FALSE(fixture.storage.Has(bundle));
  EXPECT_EQ(fixture.Said("book: book.epub: the viewer removes the unfinished bundle (ok)"), 1U);
  EXPECT_EQ(fixture.importer.BooksMade(), 0U);
}

}  // namespace
