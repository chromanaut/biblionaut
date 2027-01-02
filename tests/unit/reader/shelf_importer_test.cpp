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
#include "core/input.h"
#include "core/storage.h"
#include "core/trace_stream.h"
#include "core/work_slice.h"
#include "epub/bundle.h"
#include "epub/memory_budget.h"
#include "input_fakes.h"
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

// The number of lines, of ten bytes each, that makes a chapter long enough for
// the importer to import its start separately.
constexpr std::size_t kLongChapter = 5000;

// A card with a book of `chapters` chapters of `lines` lines each, a shelf, and
// a shelf importer.
struct Fixture {
  explicit Fixture(std::size_t chapters = 3, std::size_t lines = 5) {
    EXPECT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
    EXPECT_EQ(storage.MakeDirectory("/books"), bn::core::StorageStatus::kOk);
    storage.Put(std::string(kEpub), bn::test::Epub(bn::test::BookOfChapters(chapters, lines)));
  }

  void PutChapterWithHeading(std::size_t lines) {
    std::vector<bn::test::BookFile> files = bn::test::BookOfChapters(1, lines);
    bn::test::AddContents(files, {{.label = "a part", .target = "text/c0.xhtml#part"}});
    for (bn::test::BookFile& file : files) {
      if (file.name == "OPS/text/c0.xhtml") {
        file.contents.replace(file.contents.find("<p>"), 3, "<p id=\"part\">");
      }
    }
    storage.Put(std::string(kEpub), bn::test::Epub(files));
  }

  // Makes the book's bundle with the book importer, without any chapter.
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

  // Opens the book in the shelf. Returns whether it opened.
  bool Open() {
    if (!shelf.BeginOpen("book.epub").empty()) {
      return false;
    }
    while (shelf.OpenStep()) {
    }
    return shelf.Opened();
  }

  // Opens the bundle again. Returns whether it opened.
  bool Reopen() {
    if (!shelf.BeginReopen().empty()) {
      return false;
    }
    while (shelf.OpenStep()) {
    }
    return shelf.Opened();
  }

  // Stop after the importer makes the folder, before it creates the file.
  void PrepareBundleFolder() {
    const std::string folder(BookShelf::kBundles);
    ASSERT_FALSE(Open());
    ASSERT_FALSE(storage.Has(folder));
    importer.BeginBundle("a test", clock.NowUs());
    ASSERT_EQ(importer.Step(), Result::kNeedsImporter);
    ASSERT_TRUE(importer.Allocate());
    for (int i = 0; i < 10000 && !storage.Has(folder); ++i) {
      ASSERT_EQ(importer.Step(), Result::kWorking);
    }
    ASSERT_TRUE(storage.Has(folder));
    ASSERT_FALSE(storage.Has(BundleOf(kEpub)));
  }

  // Steps the importer until Step() returns something other than kWorking.
  Result Run() {
    for (int step = 0; step < 1'000'000; ++step) {
      const Result result = importer.Step();
      if (result != Result::kWorking) {
        return result;
      }
    }
    return Result::kWorking;
  }

  // Imports `start` of a chapter, or the whole chapter, and ends the import.
  // Returns whether that succeeded and the bundle stayed open.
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

  // Returns the state of chapter `chapter` in the shelf's bundle.
  ChapterState StateOf(std::size_t chapter) {
    const std::expected<bn::epub::BundleChapter, bn::epub::BundleStatus> record = shelf.Bundle().ReadChapter(chapter);
    EXPECT_TRUE(record.has_value());
    return record.value_or(bn::epub::BundleChapter{}).state;
  }

  // Returns how many logged lines contain `text`.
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
    // The object is destroyed before it writes this group.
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

TEST(ForegroundImport, OpensAMissingContentsCacheOnceAndYieldsBeforeWriting) {
  using Step = ForegroundImport::Work;
  Fixture fixture;
  fixture.PutChapterWithHeading(5);
  fixture.MakeBundle();
  ASSERT_TRUE(fixture.Open());
  const std::string path = fixture.shelf.BundlePath() + ".toc";
  ForegroundImport run(fixture.shelf, fixture.importer);
  run.BeginChapter(0, fixture.clock.NowUs());
  ASSERT_TRUE(fixture.importer.Allocate());
  ASSERT_EQ(fixture.Run(), Result::kLending);

  // A press arrives while the card opens the cache.
  bn::test::FakeInput input;
  std::vector<bn::core::OpenMode> attempts;
  fixture.storage.onOpen = [&](std::string_view name, bn::core::OpenMode mode) {
    if (name == path) {
      attempts.push_back(mode);
      fixture.clock.now += 20'000;
      input.Press(bn::core::Button::kDown, fixture.clock.NowUs());
    }
  };
  ASSERT_EQ(bn::core::RunSlice({fixture.clock, UINT64_MAX, &input}, Step::kMore, [&] { return run.Step(); }),
            Step::kMore);
  ASSERT_EQ(attempts, std::vector{bn::core::OpenMode::kUpdateOrCreate});
  ASSERT_TRUE(fixture.storage.entries.contains(path));
  EXPECT_TRUE(fixture.storage.Contents(path).empty());
  EXPECT_EQ(run.Cancel(), Step::kEnd);
  EXPECT_EQ(run.End([] { return true; }), Step::kReady);
  EXPECT_EQ(fixture.storage.OpenCount(), 1);
  EXPECT_EQ(fixture.StateOf(0), ChapterState::kWhole);
}

TEST(ForegroundImport, YieldsAfterWritingAndClosingTheContentsCacheBeforeReturningTheBundle) {
  using Step = ForegroundImport::Work;
  for (const bool cancel : {false, true}) {
    Fixture fixture;
    fixture.PutChapterWithHeading(5);
    fixture.MakeBundle();
    ASSERT_TRUE(fixture.Open());
    const std::string path = fixture.shelf.BundlePath() + ".toc";
    ForegroundImport run(fixture.shelf, fixture.importer);
    run.BeginChapter(0, fixture.clock.NowUs());
    ASSERT_TRUE(fixture.importer.Allocate());
    ASSERT_EQ(fixture.Run(), Result::kLending);
    for (int i = 0; i < 10000 && !fixture.storage.entries.contains(path); ++i) {
      ASSERT_EQ(run.Step(), Step::kMore);
    }
    ASSERT_TRUE(fixture.storage.entries.contains(path));
    ASSERT_TRUE(fixture.storage.Contents(path).empty());
    ASSERT_EQ(fixture.importer.ChaptersImported(), 1U);
    const int opens = fixture.storage.opens;
    const int closes = fixture.storage.closes;

    // The last sector takes the rest of the slice. The card still has the
    // cache open, and the chapter is already safe to keep.
    const auto until = fixture.clock.NowUs() + 20'000;
    ASSERT_EQ(bn::core::RunSlice({fixture.clock, until}, Step::kMore,
                                 [&] {
                                   const Step result = run.Step();
                                   if (!fixture.storage.Contents(path).empty()) {
                                     fixture.clock.now = until;
                                   }
                                   return result;
                                 }),
              Step::kMore);
    ASSERT_EQ(fixture.storage.Contents(path).size(), 512U);
    EXPECT_EQ(fixture.storage.closes, closes);
    if (cancel) {
      EXPECT_EQ(run.Cancel(), Step::kEnd);
    } else {
      // A press during the close gets a turn before End() reopens the bundle.
      bn::test::FakeInput input;
      input.Press(bn::core::Button::kDown, fixture.clock.NowUs());
      ASSERT_EQ(bn::core::RunSlice({fixture.clock, UINT64_MAX, &input}, Step::kMore, [&] { return run.Step(); }),
                Step::kMore);
      EXPECT_EQ(fixture.storage.closes, closes + 1);
      EXPECT_EQ(fixture.storage.opens, opens);
      EXPECT_EQ(run.Step(), Step::kEnd);
    }
    EXPECT_EQ(run.End([] { return true; }), Step::kReady);
    EXPECT_EQ(fixture.storage.opens, opens + 1);
    EXPECT_EQ(fixture.storage.OpenCount(), 1);
    EXPECT_EQ(fixture.StateOf(0), ChapterState::kWhole);
  }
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
  // Cancel after reopening for update but before the first bundle read.
  const auto opens = fixture.storage.opens;
  const auto reads = fixture.storage.reads.size();
  ASSERT_EQ(run.Step(), Step::kMore);
  EXPECT_EQ(fixture.storage.opens, opens + 1);
  EXPECT_EQ(fixture.storage.reads.size(), reads);
  ASSERT_EQ(run.Cancel(), Step::kEnd);
  EXPECT_EQ(run.End([&fixture] {
    EXPECT_EQ(fixture.storage.OpenCount(), 1);
    return false;
  }),
            Step::kNoMemory);
  EXPECT_EQ(fixture.storage.opens, opens + 2);  // Reopened for reading.
  EXPECT_EQ(fixture.StateOf(1), ChapterState::kNotImported);
}

// Use the shelf and importer above without a viewer, page finder or panel.
TEST(ImportAhead, YieldsDuringTheSearchAndTheImportWithoutLosingTheChapter) {
  Fixture fixture;
  fixture.MakeBundle();
  ASSERT_TRUE(fixture.Open());
  ASSERT_TRUE(fixture.Import(0));
  ImportAhead run(fixture.shelf, fixture.importer, fixture.clock, fixture.stream, ImportAhead::Reach::kRestOfBook);
  bn::test::FakeInput input;
  input.Press(bn::core::Button::kDown, 0);
  const bn::core::Deadline deadline{fixture.clock, UINT64_MAX, &input};
  ASSERT_EQ(run.Step({.chapter = 0, .rested = true}, false, deadline), Work::kMore);
  ASSERT_EQ(run.Step({.chapter = 0, .rested = true}, false, deadline), Work::kAllocate);
  ASSERT_EQ(fixture.importer.Chapter(), 1U);
  ASSERT_TRUE(fixture.importer.Allocate());
  EXPECT_EQ(run.Step({.chapter = 0, .rested = true}, false, deadline), Work::kMore);
  EXPECT_EQ(run.Imported(), 0U);
  bn::core::InputEvent event{};
  ASSERT_TRUE(input.Next(event));
  EXPECT_EQ(run.Step({.chapter = 0, .rested = true}, false, deadline), Work::kImported);
  EXPECT_EQ(run.Imported(), 1U);
  EXPECT_EQ(run.End(false, [] { return true; }), Finish::kReady);
  EXPECT_EQ(fixture.StateOf(1), ChapterState::kWhole);
}

TEST(ImportAhead, YieldsWithTheFileLentBeforeTheFirstReadAndCanHandItOver) {
  Fixture fixture;
  fixture.MakeBundle();
  ASSERT_TRUE(fixture.Open());
  ASSERT_TRUE(fixture.Import(0));
  ImportAhead run(fixture.shelf, fixture.importer, fixture.clock, fixture.stream, ImportAhead::Reach::kRestOfBook);
  ASSERT_EQ(run.Step({.chapter = 0, .rested = true}, false, {fixture.clock, UINT64_MAX}), Work::kAllocate);
  ASSERT_TRUE(fixture.importer.Allocate());

  // Let the lookup finish with no time left for the EPUB.
  const auto opens = fixture.storage.opens;
  ASSERT_EQ(run.Step({.chapter = 0, .rested = true}, false, {fixture.clock, 0}), Work::kMore);
  EXPECT_EQ(fixture.storage.opens, opens);
  // Each handle can take a turn. Stop after finding the ZIP directory.
  const auto beforeZip = fixture.storage.reads.size();
  for (int step = 0; step < 10 && fixture.storage.reads.size() == beforeZip; ++step) {
    ASSERT_EQ(run.Step({.chapter = 0, .rested = true}, false, {fixture.clock, 0}), Work::kMore);
  }
  ASSERT_GT(fixture.storage.reads.size(), beforeZip);
  ASSERT_EQ(fixture.storage.opens, opens + 2);

  // The shelf already checked the ZIP directory. The next step lends
  // the bundle to the importer. A press must defer its first read.
  ASSERT_TRUE(fixture.shelf.EpubChecked());
  bn::test::FakeInput input;
  input.Press(bn::core::Button::kDown, fixture.clock.NowUs());
  const auto reads = fixture.storage.reads.size();
  const auto beforeLoan = fixture.storage.opens;
  ASSERT_EQ(run.Step({.chapter = 0, .rested = true}, false, {fixture.clock, UINT64_MAX, &input}), Work::kMore);
  EXPECT_EQ(fixture.storage.opens, beforeLoan + 1);
  EXPECT_EQ(fixture.storage.reads.size(), reads);
  bn::core::InputEvent event{};
  ASSERT_TRUE(input.Next(event));
  ASSERT_EQ(run.Press(0, Destination::kNextChapter, true), Response::kContinue);
  run.HandOver();
  ForegroundImport foreground(fixture.shelf, fixture.importer);
  foreground.TakeOver(fixture.clock.NowUs());
  using Step = ForegroundImport::Work;
  auto work = Step::kMore;
  for (int step = 0; step < 10000 && work == Step::kMore; ++step) {
    work = foreground.Step();
  }
  ASSERT_EQ(work, Step::kEnd);
  EXPECT_FALSE(foreground.Failed());
  EXPECT_EQ(fixture.storage.opens, beforeLoan + 1);
  EXPECT_EQ(foreground.End([] { return true; }), Step::kReady);
  EXPECT_EQ(fixture.StateOf(1), ChapterState::kWhole);
}

TEST(ImportAhead, PausesThenHandsTheSameChapterToTheForeground) {
  Fixture fixture;
  fixture.MakeBundle();
  ASSERT_TRUE(fixture.Open());
  ASSERT_TRUE(fixture.Import(0));
  ImportAhead run(fixture.shelf, fixture.importer, fixture.clock, fixture.stream, ImportAhead::Reach::kRestOfBook);
  ASSERT_EQ(run.Step({.chapter = 0, .rested = true}, false, {fixture.clock, fixture.clock.NowUs() + 10000}),
            Work::kAllocate);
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
  ASSERT_EQ(run.Step({.chapter = 1, .rested = true}, false, {fixture.clock, 0}), Work::kAllocate);
  ASSERT_TRUE(fixture.importer.Allocate());
  EXPECT_TRUE(run.ForRestOf(1));
  EXPECT_FALSE(run.ForRestOf(2));
  // While the importer has the memory of the pages, a press for the next page
  // waits for the chapter if the viewer has not kept that page. Any other press
  // for a page that the viewer has to lay out ends the run.
  EXPECT_EQ(run.Press(1, Destination::kNextPage, true), Response::kContinue);
  EXPECT_EQ(run.Press(1, Destination::kOther, true), Response::kRelease);
  EXPECT_EQ(run.Press(1, Destination::kNextPage, false), Response::kPass);
  // The run ends after this chapter, so that the viewer gets its memory back
  // and can show the chapter's pages.
  auto work = Work::kMore;
  for (int turn = 0; turn < 100000 && (work == Work::kMore || work == Work::kImported); ++turn) {
    work = run.Step({.chapter = 1, .rested = true}, false, {fixture.clock, fixture.clock.NowUs() + 1000});
  }
  ASSERT_EQ(work, Work::kEnd);
  EXPECT_TRUE(run.ForRestOf(1));
  EXPECT_EQ(run.End(false, [] { return true; }), Finish::kReady);
  EXPECT_FALSE(run.ForRestOf(1));
  EXPECT_EQ(fixture.StateOf(1), ChapterState::kWhole);
  EXPECT_EQ(fixture.StateOf(2), ChapterState::kNotImported);
  EXPECT_EQ(run.Imported(), 1U);
  ASSERT_EQ(run.Step({.chapter = 1, .rested = true}, false, {fixture.clock, fixture.clock.NowUs() + 1000}),
            Work::kAllocate);
  EXPECT_EQ(fixture.importer.Chapter(), 2U);
  EXPECT_FALSE(run.ForRestOf(2));
  // The next page is in the chapter shown, so it does not need chapter 3.
  ASSERT_TRUE(fixture.importer.Allocate());
  EXPECT_EQ(run.Press(1, Destination::kNextPage, true), Response::kRelease);
}

// Steps `run` with the page `shown` until it returns something other than
// kMore. Fails if the run has to wait.
Work StepWithoutAWait(Fixture& fixture, ImportAhead& run, const ImportAhead::Shown& shown) {
  auto work = Work::kMore;
  for (int turn = 0; turn < 100000 && work == Work::kMore; ++turn) {
    if (!run.MayRun(shown)) {
      ADD_FAILURE() << "the run waits in turn " << turn;
      return work;
    }
    work = run.Step(shown, false, {fixture.clock, fixture.clock.NowUs() + 1000});
  }
  return work;
}

TEST(ImportAhead, EndsAfterTheChapterThatDownNeedsWithoutPsram) {
  Fixture fixture(4);
  fixture.MakeBundle();
  ASSERT_TRUE(fixture.Open());
  ASSERT_TRUE(fixture.Import(0));
  ImportAhead run(fixture.shelf, fixture.importer, fixture.clock, fixture.stream, ImportAhead::Reach::kRestOfBook);
  ImportAhead::Shown shown{.chapter = 0, .endsChapter = true, .missing = 1};
  ASSERT_EQ(StepWithoutAWait(fixture, run, shown), Work::kAllocate);
  ASSERT_EQ(fixture.importer.Chapter(), 1U);
  ASSERT_TRUE(fixture.importer.Allocate());
  // The page finder has no memory now, and cannot report the missing chapter.
  shown.missing.reset();
  EXPECT_EQ(StepWithoutAWait(fixture, run, shown), Work::kImported);
  EXPECT_EQ(StepWithoutAWait(fixture, run, shown), Work::kEnd);
  EXPECT_EQ(run.End(false, [] { return true; }), Finish::kReady);
  EXPECT_EQ(fixture.StateOf(1), ChapterState::kWhole);
  EXPECT_EQ(fixture.StateOf(2), ChapterState::kNotImported);
  EXPECT_EQ(run.Imported(), 1U);
  // A press would end the import of the third chapter.
  EXPECT_FALSE(run.MayRun(shown));
  shown.rested = true;
  EXPECT_TRUE(run.MayRun(shown));
}

TEST(ImportAhead, GoesOnAfterTheChapterThatDownNeedsWithPsram) {
  Fixture fixture(4);
  fixture.MakeBundle();
  ASSERT_TRUE(fixture.Open());
  ASSERT_TRUE(fixture.Import(0));
  ImportAhead run(fixture.shelf, fixture.importer, fixture.clock, fixture.stream, ImportAhead::Reach::kRestOfBook);
  ImportAhead::Shown shown{.chapter = 0, .endsChapter = true, .missing = 1, .keepsPages = true};
  const std::size_t opened = fixture.Said(": the viewer imports it from ");
  ASSERT_EQ(StepWithoutAWait(fixture, run, shown), Work::kAllocate);
  ASSERT_TRUE(fixture.importer.Allocate());
  EXPECT_EQ(StepWithoutAWait(fixture, run, shown), Work::kImported);
  EXPECT_EQ(fixture.StateOf(1), ChapterState::kWhole);
  // The page finder has found the first page of the second chapter.
  shown.missing.reset();
  EXPECT_EQ(StepWithoutAWait(fixture, run, shown), Work::kImported);
  EXPECT_EQ(StepWithoutAWait(fixture, run, shown), Work::kImported);
  EXPECT_EQ(StepWithoutAWait(fixture, run, shown), Work::kEnd);
  EXPECT_EQ(run.Imported(), 3U);
  // The run opened the EPUB only once.
  EXPECT_EQ(fixture.Said(": the viewer imports it from ") - opened, 1U);
}

TEST(ImportAhead, WaitsBetweenTwoChaptersWithPsramOnceUpNeedsAnother) {
  // The run begins after a rest, because the chapter before the one shown is
  // not imported. A press then pauses it.
  Fixture fixture(5);
  fixture.MakeBundle();
  ASSERT_TRUE(fixture.Open());
  ASSERT_TRUE(fixture.Import(2));
  ImportAhead run(fixture.shelf, fixture.importer, fixture.clock, fixture.stream, ImportAhead::Reach::kRestOfBook);
  ImportAhead::Shown shown{.chapter = 2, .rested = true, .keepsPages = true};
  ASSERT_EQ(StepWithoutAWait(fixture, run, shown), Work::kAllocate);
  ASSERT_TRUE(fixture.importer.Allocate());
  ASSERT_EQ(run.Step(shown, false, {fixture.clock, fixture.clock.NowUs()}), Work::kMore);
  ASSERT_EQ(run.Press(2, Destination::kNextPage, false), Response::kPass);
  // A press that ended the run would also end the paused import, so the import
  // continues. The next chapter waits.
  shown.rested = false;
  EXPECT_EQ(StepWithoutAWait(fixture, run, shown), Work::kImported);
  EXPECT_EQ(fixture.StateOf(3), ChapterState::kWhole);
  EXPECT_FALSE(run.MayRun(shown));
  shown.rested = true;
  EXPECT_EQ(StepWithoutAWait(fixture, run, shown), Work::kImported);
  EXPECT_EQ(fixture.StateOf(4), ChapterState::kWhole);
}

TEST(ImportAhead, WaitsToContinueWithoutPsramOnAPageThatDoesNotEndItsChapter) {
  Fixture fixture;
  fixture.MakeBundle();
  ASSERT_TRUE(fixture.Open());
  ASSERT_TRUE(fixture.Import(0));
  ImportAhead run(fixture.shelf, fixture.importer, fixture.clock, fixture.stream, ImportAhead::Reach::kRestOfBook);
  ImportAhead::Shown shown{.chapter = 0, .rested = true};
  ASSERT_EQ(StepWithoutAWait(fixture, run, shown), Work::kAllocate);
  ASSERT_TRUE(fixture.importer.Allocate());
  ASSERT_EQ(run.Step(shown, false, {fixture.clock, fixture.clock.NowUs()}), Work::kMore);
  ASSERT_EQ(run.Press(0, Destination::kKeptPage, true), Response::kShowKept);
  shown.rested = false;
  EXPECT_FALSE(run.MayRun(shown));
  // On the last page, Down needs the chapter that the run is importing.
  shown.endsChapter = true;
  EXPECT_TRUE(run.MayRun(shown));
}

TEST(ImportAhead, WaitsForARestWithPsramWhereUpNeedsAnotherChapter) {
  Fixture fixture(4);
  fixture.MakeBundle();
  ASSERT_TRUE(fixture.Open());
  ASSERT_TRUE(fixture.Import(2));
  ImportAhead run(fixture.shelf, fixture.importer, fixture.clock, fixture.stream, ImportAhead::Reach::kRestOfBook);
  ImportAhead::Shown shown{.chapter = 2, .keepsPages = true};
  // The run reads the records first, and then waits.
  ASSERT_TRUE(run.MayRun(shown));
  ASSERT_EQ(run.Step(shown, false, {fixture.clock, UINT64_MAX}), Work::kMore);
  EXPECT_FALSE(run.MayRun(shown));
  EXPECT_FALSE(run.Active());
  shown.rested = true;
  ASSERT_TRUE(run.MayRun(shown));
  ASSERT_EQ(run.Step(shown, false, {fixture.clock, UINT64_MAX}), Work::kAllocate);
  EXPECT_EQ(fixture.importer.Chapter(), 3U);
}

TEST(ImportAhead, ReleasesBetweenChaptersWithoutAbandoningOne) {
  Fixture fixture;
  fixture.MakeBundle();
  ASSERT_TRUE(fixture.Open());
  ImportAhead run(fixture.shelf, fixture.importer, fixture.clock, fixture.stream, ImportAhead::Reach::kRestOfBook);
  ASSERT_EQ(run.Step({.chapter = 0, .rested = true}, false, {fixture.clock, 0}), Work::kAllocate);
  ASSERT_TRUE(fixture.importer.Allocate());
  ASSERT_EQ(run.Step({.chapter = 0, .rested = true}, false, {fixture.clock, fixture.clock.NowUs() + 10000000}),
            Work::kImported);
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
  ASSERT_EQ(run.Step({.chapter = 0, .rested = true}, false, {fixture.clock, 0}), Work::kAllocate);
  ASSERT_TRUE(fixture.importer.Allocate());
  for (int turn = 0; turn < 100000 && !run.HoldsBundle(); ++turn) {
    ASSERT_EQ(run.Step({.chapter = 0, .rested = true}, false, {fixture.clock, 0}), Work::kMore);
  }
  ASSERT_TRUE(run.HoldsBundle());
  EXPECT_EQ(run.Press(0, Destination::kNextChapter, true), Response::kWait);
  fixture.storage.failSyncs = true;
  ASSERT_EQ(run.Step({.chapter = 0, .rested = true}, false, {fixture.clock, fixture.clock.NowUs() + 10000000}),
            Work::kEnd);
  fixture.storage.failSyncs = false;
  ASSERT_EQ(run.End(false, [] { return true; }), Finish::kReopen);
  ASSERT_TRUE(run.Reopen().empty());
  EXPECT_EQ(run.Press(0, Destination::kOther, false), Response::kWait);
  EXPECT_EQ(run.Step({.chapter = 0, .rested = true}, false, {fixture.clock, fixture.clock.NowUs() + 10000000}),
            Work::kReopened);
  EXPECT_FALSE(run.HoldsBundle());
  EXPECT_EQ(run.Abandoned(), 0U);
}

TEST(ImportAhead, ReportsFailedPageRestorationAfterReleasingTheImporter) {
  Fixture fixture;
  fixture.MakeBundle();
  ASSERT_TRUE(fixture.Open());
  ImportAhead run(fixture.shelf, fixture.importer, fixture.clock, fixture.stream, ImportAhead::Reach::kRestOfBook);
  ASSERT_EQ(run.Step({.chapter = 0, .rested = true}, false, {fixture.clock, 0}), Work::kAllocate);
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
  EXPECT_EQ(fixture.importer.Step(), Result::kNeedsImporter);
  ASSERT_TRUE(fixture.importer.Allocate());
  // The importer opens the EPUB before the shelf lends it the bundle's file.
  ASSERT_EQ(fixture.Run(), Result::kLending);
  EXPECT_EQ(fixture.Said("book: chapter 2: the viewer imports it from /books/book.epub"), 1U);
  ASSERT_EQ(fixture.Run(), Result::kDone);
  EXPECT_EQ(fixture.Said("book: chapter 2 imported in "), 1U);
  EXPECT_EQ(fixture.importer.ChaptersImported(), 1U);

  // The shelf still has the bundle open, and reads the new chapter from it.
  EXPECT_FALSE(fixture.importer.End());
  EXPECT_EQ(fixture.StateOf(1), ChapterState::kWhole);
  EXPECT_EQ(fixture.StateOf(0), ChapterState::kNotImported);
  EXPECT_EQ(fixture.storage.OpenCount(), 1);
  EXPECT_EQ(fixture.Said("could not"), 0U);
}

TEST(ShelfImporter, YieldsWhileOpeningAnEpubWithTheLongestComment) {
  Fixture fixture;
  auto book = fixture.storage.Contents(std::string(kEpub));
  // The last two bytes of the end record give the comment length.
  book[book.size() - 2] = 0xff;
  book.back() = 0xff;
  book.insert(book.end(), 65'535, 'c');
  fixture.storage.Put(std::string(kEpub), book);
  fixture.MakeBundle();
  ASSERT_TRUE(fixture.Open());
  ASSERT_TRUE(fixture.shelf.EpubChecked());

  fixture.importer.BeginChapter(1, fixture.clock.NowUs());
  ASSERT_TRUE(fixture.importer.Allocate());
  Result result = Result::kWorking;
  for (int step = 0; result == Result::kWorking && step < 300; ++step) {
    const auto reads = fixture.storage.reads.size();
    result = fixture.importer.Step();
    EXPECT_LE(fixture.storage.reads.size() - reads, 2U);
  }
  ASSERT_EQ(result, Result::kLending);
  ASSERT_EQ(fixture.Run(), Result::kDone);
  EXPECT_FALSE(fixture.importer.End());
  EXPECT_EQ(fixture.StateOf(1), ChapterState::kWhole);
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

  // No element has this id, so the importer imports the whole chapter, as it
  // does without a start.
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
  fixture.PutChapterWithHeading(kLongChapter);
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
  // StopAfter() ignores a start with an id, because the importer may have passed
  // that element already.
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
      continue;  // Another read failed, or none did.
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
  // No chapter has been imported yet.
  EXPECT_FALSE(fixture.importer.ImportNext(1, fixture.clock.NowUs()));

  fixture.importer.BeginChapter(1, fixture.clock.NowUs());
  ASSERT_TRUE(fixture.importer.Allocate());
  ASSERT_EQ(fixture.Run(), Result::kLending);
  ASSERT_EQ(fixture.Run(), Result::kDone);
  for (const std::size_t chapter : {std::size_t{2}, std::size_t{3}, std::size_t{0}}) {
    const auto reads = fixture.storage.reads.size();
    ASSERT_TRUE(fixture.importer.ImportNext(chapter, fixture.clock.NowUs()));
    EXPECT_EQ(fixture.storage.reads.size(), reads);
    ASSERT_EQ(fixture.Run(), Result::kDone) << "chapter " << chapter;
    // Between two chapters, the shelf can read the bundle through the same
    // file.
    EXPECT_EQ(fixture.StateOf(chapter), ChapterState::kWhole) << "chapter " << chapter;
  }
  EXPECT_EQ(fixture.importer.ChaptersImported(), 4U);
  EXPECT_FALSE(fixture.importer.End());
  for (std::size_t chapter = 0; chapter < 4; ++chapter) {
    EXPECT_EQ(fixture.StateOf(chapter), ChapterState::kWhole) << "chapter " << chapter;
  }
  // The importer opened the EPUB only once.
  EXPECT_EQ(fixture.Said(": the viewer imports it from "), 1U);
  EXPECT_EQ(fixture.Said(" imported in "), 4U);
  // ImportNext() does not work after End().
  EXPECT_FALSE(fixture.importer.ImportNext(1, fixture.clock.NowUs()));
}

TEST(ShelfImporter, GivesTheShelfItsFileBackWhereAnImportIsAbandonedBeforeItsCommit) {
  // The chapters are long enough that the importer writes pages of the segment
  // before it commits.
  Fixture fixture(2, 600);
  fixture.MakeBundle();
  ASSERT_TRUE(fixture.Open());
  const std::string bundle = BundleOf(kEpub);
  const std::size_t made = fixture.storage.Contents(bundle).size();
  fixture.importer.BeginChapter(1, fixture.clock.NowUs());
  ASSERT_TRUE(fixture.importer.Allocate());
  ASSERT_EQ(fixture.Run(), Result::kLending);
  // Stop after the importer has written a part of the segment.
  for (int step = 0; step < 100000 && fixture.storage.Contents(bundle).size() == made; ++step) {
    ASSERT_EQ(fixture.importer.Step(), Result::kWorking);
  }
  ASSERT_GT(fixture.storage.Contents(bundle).size(), made);
  ASSERT_FALSE(fixture.importer.Committing());

  // The bundle does not refer to what the importer wrote, so it stays open.
  EXPECT_FALSE(fixture.importer.End());
  EXPECT_TRUE(fixture.shelf.Bundle().IsOpen());
  EXPECT_EQ(fixture.StateOf(1), ChapterState::kNotImported);
  EXPECT_EQ(fixture.StateOf(0), ChapterState::kNotImported);
  EXPECT_EQ(fixture.storage.OpenCount(), 1);
  EXPECT_EQ(fixture.importer.ChaptersImported(), 0U);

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
  // Nothing else can read the bundle during a commit.
  ASSERT_EQ(fixture.importer.Step(), Result::kWorking);
  ASSERT_TRUE(fixture.importer.Committing());
  EXPECT_EQ(fixture.shelf.Bundle().ReadChapter(0), std::unexpected(bn::epub::BundleStatus::kMisused));

  // The commit may or may not be complete on the card, so the shelf has to open
  // the bundle again.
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
  // The shelf did not lend the bundle's file, so the bundle stays open.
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
    // Until the shelf lends its file, the importer reads only the EPUB.
    const Result result = fixture.Run();
    fixture.storage.failReadAfter = -1;
    if (fixture.storage.readsFailed == 0) {
      ASSERT_EQ(result, Result::kLending);
      break;  // Opening the EPUB makes only `after` reads.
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
  // This step finds the EPUB. Opening it needs the importer.
  EXPECT_EQ(fixture.importer.Step(), Result::kNeedsImporter);
  EXPECT_EQ(fixture.Said("book: book.epub: the viewer makes its bundle from /books/book.epub"), 1U);
  EXPECT_EQ(fixture.importer.Step(), Result::kNeedsImporter);
  ASSERT_TRUE(fixture.importer.Allocate());
  ASSERT_EQ(fixture.Run(), Result::kDone);
  EXPECT_EQ(fixture.importer.BooksMade(), 1U);
  EXPECT_EQ(fixture.Said("book: book.epub: its bundle made in "), 1U);
  EXPECT_FALSE(fixture.importer.End());

  // The shelf can open the new bundle, which has no chapters yet.
  ASSERT_TRUE(fixture.Open());
  EXPECT_EQ(fixture.shelf.Chapters(), 3U);
  EXPECT_EQ(fixture.StateOf(0), ChapterState::kNotImported);
}

TEST(ShelfImporter, StopsBeforeCreatingTheBundleAndKeepsTheOldFileIfCreationFails) {
  const std::string bundle = BundleOf(kEpub);
  for (const bool cancel : {true, false}) {
    Fixture fixture;
    ASSERT_NO_FATAL_FAILURE(fixture.PrepareBundleFolder());

    // End() only owns the file after a successful create.
    const std::vector<std::uint8_t> previous{1, 2, 3};
    fixture.storage.Put(bundle, previous);
    if (!cancel) {
      fixture.storage.failCreates = bn::core::StorageStatus::kNoSpace;
      EXPECT_EQ(fixture.importer.Step(), Result::kFailed);
      EXPECT_EQ(fixture.importer.Why(), NotImported::kCardFull);
    }
    EXPECT_FALSE(fixture.importer.End());
    ASSERT_TRUE(fixture.storage.Has(bundle));
    EXPECT_EQ(fixture.storage.Contents(bundle), previous);
    EXPECT_EQ(fixture.storage.OpenCount(), 0);
  }
}

TEST(ShelfImporter, YieldsAfterCreationAndRemovesTheEmptyBundleOnCancelOrWriteFailure) {
  const std::string bundle = BundleOf(kEpub);
  for (const bool cancel : {true, false}) {
    Fixture fixture;
    ASSERT_NO_FATAL_FAILURE(fixture.PrepareBundleFolder());
    bn::test::FakeInput input;
    input.Press(bn::core::Button::kDown, fixture.clock.NowUs());
    const int writes = fixture.storage.writes;
    ASSERT_EQ(bn::core::RunSlice({fixture.clock, UINT64_MAX, &input}, Result::kWorking,
                                 [&] { return fixture.importer.Step(); }),
              Result::kWorking);
    ASSERT_TRUE(fixture.storage.Has(bundle));
    EXPECT_EQ(fixture.storage.writes, writes);
    EXPECT_TRUE(fixture.storage.Contents(bundle).empty());

    if (!cancel) {
      fixture.storage.failWrites = bn::core::StorageStatus::kNoSpace;
      EXPECT_EQ(fixture.importer.Step(), Result::kFailed);
      EXPECT_EQ(fixture.importer.Why(), NotImported::kCardFull);
    }
    EXPECT_FALSE(fixture.importer.End());
    EXPECT_FALSE(fixture.storage.Has(bundle));
    EXPECT_EQ(fixture.storage.OpenCount(), 0);
    EXPECT_EQ(fixture.Said("book: book.epub: the viewer removes the unfinished bundle (ok)"), 1U);
    EXPECT_EQ(fixture.importer.BooksMade(), 0U);
  }
}

}  // namespace
