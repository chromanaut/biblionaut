#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "books/book_importer.h"
#include "books/card_paths.h"
#include "bundle_builder.h"
#include "core/block_file.h"
#include "core/memory_probe.h"
#include "core/trace.h"  // IWYU pragma: keep (default BN_TRACE_LEVEL)
#include "epub/bundle.h"
#include "epub/chapter_import.h"
#include "epub/memory_budget.h"
#include "input_fakes.h"
#include "job_fakes.h"
#include "memory_fakes.h"
#include "reader/book_viewer.h"
#include "storage_fakes.h"
#include "test_books.h"
#include "viewer_fixture.h"

// The chapters that the viewer imports when the reader reaches them, and the
// bundles that it makes.

namespace {

using bn::core::Button;
using bn::core::RefreshMode;
using bn::epub::ChapterState;
using bn::reader::BookViewer;
using bn::test::viewer::Fixture;
using bn::test::viewer::SaidAt;
using bn::test::viewer::Short;
using bn::test::viewer::SteppingClock;
using State = BookViewer::State;

// ---- Chapters not imported yet ----

TEST(BookViewer, WaitsForTheImportWorkerAndCancelsItToSleep) {
  bn::test::ControlledJobs worker;
  worker.held = true;
  worker.wakes = true;
  Fixture fixture;
  fixture.EpubBook("book", "/books/book.epub", 2, 1000, {0});
  fixture.Start();
  fixture.Settle();
  fixture.viewer->UseImportJobs(worker);
  fixture.Press(Button::kRight);
  for (int turn = 0; turn < 1000 && worker.polls == 0; ++turn) {
    fixture.display.busy = false;
    fixture.viewer->Tick();
  }
  ASSERT_EQ(worker.polls, 1U) << fixture.AllLines();
  EXPECT_FALSE(fixture.viewer->WorkWaiting());
  EXPECT_FALSE(fixture.viewer->Idle());
  worker.wakes = false;
  EXPECT_TRUE(fixture.viewer->WorkWaiting());
  fixture.viewer->Tick();
  EXPECT_EQ(worker.polls, 2U);
  fixture.viewer->Sleep();
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->CurrentState(), State::kAsleep);
  EXPECT_EQ(worker.canceled, 1U);
  EXPECT_EQ(worker.pending, nullptr);
  EXPECT_EQ(fixture.StateOf("book", 1), ChapterState::kNotImported);
}

TEST(BookViewer, ReopensAfterRepeatedSleepAndShutdownDuringImportAndUsesTheSameWorkerAgain) {
  bn::test::ControlledJobs worker;
  Fixture fixture;
  fixture.EpubBook("book", "/books/book.epub", 2, 1000, {0});
  for (unsigned cycle = 0; cycle < 6; ++cycle) {
    SCOPED_TRACE(cycle);
    worker.held = true;
    worker.wakes = true;
    fixture.StartAgain();
    fixture.viewer->UseImportJobs(worker);
    fixture.Press(Button::kRight);
    for (int turn = 0; turn < 1000 && !worker.pending; ++turn) {
      fixture.display.busy = false;
      fixture.viewer->Tick();
    }
    ASSERT_NE(worker.pending, nullptr);
    if (cycle % 2 == 0) {
      fixture.viewer->Sleep();
      fixture.Settle();
      ASSERT_EQ(fixture.viewer->CurrentState(), State::kAsleep);
    }
    fixture.Stop();
    ASSERT_EQ(worker.pending, nullptr);
    EXPECT_EQ(worker.canceled, cycle + 1);
    ASSERT_EQ(fixture.StateOf("book", 1), ChapterState::kNotImported);
  }
  worker.held = false;
  worker.wakes = false;
  const auto submitted = worker.submitted;
  fixture.StartAgain();
  fixture.viewer->UseImportJobs(worker);
  fixture.Go(Button::kRight);
  EXPECT_GT(worker.submitted, submitted);
  EXPECT_EQ(worker.pending, nullptr);
  EXPECT_EQ(fixture.StateOf("book", 1), ChapterState::kWhole);
}

TEST(BookViewer, ImportsAChapterWhenItReachesIt) {
  Fixture fixture;
  // Each chapter has one page. The paragraphs of an EPUB have space between
  // them, so five of them fill a page.
  fixture.EpubBook("book", "/books/book.epub", 3, 5);
  fixture.Start();
  fixture.Settle();
  // The viewer imports the first chapter when it opens the book. It lists the
  // EPUB and its bundle as one book.
  ASSERT_EQ(fixture.CardBooks(), (std::vector<std::string>{"book.epub"}));
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0") << fixture.AllLines();
  EXPECT_EQ(fixture.viewer->Lines().size(), 5U);
  EXPECT_EQ(fixture.viewer->ChaptersImported(), 1U);
  EXPECT_TRUE(fixture.Said("book: chapter 1 has not been imported: the viewer imports it"));
  EXPECT_TRUE(fixture.Said("book: chapter 1: the viewer imports it from /books/book.epub"));
  EXPECT_TRUE(fixture.Said("book: chapter 1 imported in "));
  EXPECT_EQ(fixture.viewer->MemoryGivenUp(), 0U);
  EXPECT_EQ(fixture.StateOf("book", 0), ChapterState::kWhole);
  EXPECT_EQ(fixture.StateOf("book", 1), ChapterState::kNotImported);

  fixture.Go(Button::kDown);
  EXPECT_EQ(fixture.Where(), "chapter 2 at 0+0");
  EXPECT_EQ(fixture.viewer->ChaptersImported(), 2U);
  // At a chapter that is already imported, the viewer imports nothing more.
  fixture.Go(Button::kUp);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
  fixture.Go(Button::kDown);
  EXPECT_EQ(fixture.Where(), "chapter 2 at 0+0");
  EXPECT_EQ(fixture.viewer->ChaptersImported(), 2U);
  EXPECT_EQ(fixture.StateOf("book", 1), ChapterState::kWhole);
  EXPECT_EQ(fixture.StateOf("book", 2), ChapterState::kNotImported);
  EXPECT_FALSE(fixture.Said("could not")) << fixture.AllLines();
  EXPECT_EQ(fixture.storage.OpenCount(), 1);  // The bundle, open for reading.
}

TEST(BookViewer, ImportsAChapterIntoTheBundleItHasOpenWithoutCheckingTheEpubAgain) {
  Fixture fixture;
  // The EPUB has its files spread out, so the importer reads the card for each
  // file that it opens, and separately for the directory.
  const std::string epub = Fixture::EpubOf("book");
  const std::string bundle = Fixture::BundleOf("book");
  fixture.storage.Put(epub, bn::test::Epub(bn::test::SpreadOut(bn::test::BookOfChapters(3, 5))));
  fixture.EpubBook("book", epub, 3, 5);
  fixture.Start();
  fixture.Settle();
  ASSERT_EQ(fixture.Where(), "chapter 1 at 0+0") << fixture.AllLines();
  // Counts the reads of the file at `path` in `storage`, after the first `from`
  // reads. Counts only the reads at `offset`, if it is given.
  const auto readsOf = [](const bn::test::FakeStorage& storage, const std::string& path, std::size_t from,
                          std::optional<std::uint32_t> offset = std::nullopt) {
    return std::count_if(storage.reads.begin() + static_cast<std::ptrdiff_t>(from), storage.reads.end(),
                         [&](const bn::test::FakeStorage::ReadCall& call) {
                           return call.path == path && (!offset || call.offset == *offset);
                         });
  };

  // Count what an importer reads of the EPUB to add chapter 2 to a bundle that
  // is already open. This importer checks only the EPUB's length, and not the
  // checksum of its directory. It has its own card, with the same EPUB and
  // bundle.
  bn::test::FakeStorage card;
  ASSERT_EQ(card.Start(), bn::core::StorageStatus::kOk);
  card.Put(epub, fixture.storage.Contents(epub));
  card.Put(bundle, fixture.storage.Contents(bundle));
  std::ptrdiff_t lengthOnly = 0;
  {
    alignas(4) std::array<std::uint8_t, 4096> fileBuffer{};
    alignas(4) std::array<std::uint8_t, 4096> page{};
    bn::core::BlockFile file{fileBuffer};
    bn::epub::Bundle opened{page};
    ASSERT_EQ(file.Open(card, bundle, bn::core::OpenMode::kUpdate), bn::core::StorageStatus::kOk);
    ASSERT_EQ(opened.Open(file), bn::epub::BundleStatus::kOk);
    bn::reader::BookImporter importer(card, bn::epub::kBudgetWithoutPsram);
    const std::size_t from = card.reads.size();
    ASSERT_TRUE(importer.OpenBookOf(epub, opened.Book(), bn::reader::BookImporter::Check::kLengthOnly));
    while (importer.Step()) {
    }
    ASSERT_TRUE(importer.BeginAddingTo(opened, file, bundle));
    while (importer.Step()) {
    }
    ASSERT_TRUE(importer.BeginChapter(1));
    while (importer.Step()) {
    }
    ASSERT_EQ(importer.CurrentState(), bn::reader::BookImporter::State::kAdding);
    lengthOnly = readsOf(card, epub, from);
  }
  ASSERT_GT(lengthOnly, 0);

  // Down imports chapter 2. The shelf checked the EPUB's directory when it
  // opened the book, so the viewer's importer reads only as much of the EPUB as
  // the importer above. The viewer's importer adds the chapter to the bundle
  // that the shelf has open, so nothing reads the bundle's first page again.
  const std::size_t before = fixture.storage.reads.size();
  fixture.Go(Button::kDown);
  EXPECT_EQ(fixture.Where(), "chapter 2 at 0+0") << fixture.AllLines();
  EXPECT_EQ(fixture.viewer->ChaptersImported(), 2U);
  EXPECT_EQ(readsOf(fixture.storage, epub, before), lengthOnly);
  EXPECT_EQ(readsOf(fixture.storage, bundle, before, 0), 0);
  EXPECT_EQ(fixture.StateOf("book", 1), ChapterState::kWhole);
  EXPECT_FALSE(fixture.Said("could not")) << fixture.AllLines();
  EXPECT_EQ(fixture.storage.OpenCount(), 1);  // The bundle, open for reading.

  // The viewer finds both chapters in the bundle that it has open.
  fixture.Go(Button::kUp);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
  fixture.Go(Button::kDown);
  EXPECT_EQ(fixture.Where(), "chapter 2 at 0+0");
  EXPECT_EQ(fixture.viewer->ChaptersImported(), 2U);
}

TEST(BookViewer, ChecksTheEpubAsItImportsAChapterWhereTheShelfCouldNotCheckIt) {
  const std::string epub = Fixture::EpubOf("book");
  // The reads of the EPUB while the viewer opens the book, as indexes among all
  // reads of the card since the start. All of them belong to the shelf's check
  // of the EPUB.
  std::vector<int> checkReads;
  {
    Fixture fixture;
    fixture.EpubBook("book", epub, 3, 3, {0});
    const std::size_t before = fixture.storage.reads.size();
    fixture.Start();
    fixture.Settle();
    ASSERT_EQ(fixture.Where(), "chapter 1 at 0+0");
    for (std::size_t read = before; read < fixture.storage.reads.size(); ++read) {
      if (fixture.storage.reads[read].path == epub) {
        checkReads.push_back(static_cast<int>(read - before));
      }
    }
  }
  ASSERT_FALSE(checkReads.empty());

  // Replace the EPUB with one that has the same files in another order. It has
  // the same length, but the bundle was not made from it. The card fails each
  // read of the shelf's check in turn, so the shelf uses the bundle without
  // that check. The importer must then check the EPUB itself, and must not
  // import the chapter from it.
  for (const int failed : checkReads) {
    Fixture fixture;
    fixture.EpubBook("book", epub, 3, 3, {0});
    const std::vector<std::uint8_t> reordered = bn::test::Epub(bn::test::BookOfChapters(3, 3, "xx", true));
    ASSERT_EQ(reordered.size(), fixture.storage.Contents(epub).size());
    fixture.storage.Put(epub, reordered);
    fixture.storage.failReadAfter = failed;
    fixture.storage.failReadCount = 1;
    fixture.Start();
    fixture.Settle();
    ASSERT_TRUE(fixture.Said("book: the card failed to read the EPUB of its bundle")) << "read " << failed << "\n"
                                                                                      << fixture.AllLines();
    ASSERT_EQ(fixture.Where(), "chapter 1 at 0+0") << "read " << failed;

    fixture.Go(Button::kDown);
    EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kNotImported) << "read " << failed;
    EXPECT_EQ(fixture.viewer->WhyNotImported(), BookViewer::NotImported::kNoEpub) << "read " << failed;
    EXPECT_TRUE(fixture.Said("book: chapter 2: the viewer could not import it (its EPUB is not on the card)"))
        << "read " << failed << "\n"
        << fixture.AllLines();
    EXPECT_EQ(fixture.StateOf("book", 1), ChapterState::kNotImported) << "read " << failed;
  }
}

TEST(BookViewer, ReadsItsBundleAgainAfterTheCardFailsAWriteOfAChaptersImport) {
  // The writes to the bundle during the import of chapter 2, as indexes among
  // all writes to the card since the press.
  std::vector<int> bundleWrites;
  {
    Fixture fixture;
    fixture.EpubBook("book", "/books/book.epub", 3, 3, {0});
    fixture.Start();
    fixture.Settle();
    const std::size_t before = fixture.storage.written.size();
    fixture.Go(Button::kDown);
    ASSERT_EQ(fixture.Where(), "chapter 2 at 0+0");
    for (std::size_t write = before; write < fixture.storage.written.size(); ++write) {
      if (fixture.storage.written[write].path == Fixture::BundleOf("book")) {
        bundleWrites.push_back(static_cast<int>(write - before));
      }
    }
  }
  ASSERT_GT(bundleWrites.size(), 2U);

  // The card fails each of those writes in turn. A failed write belongs to the
  // chapter's segment or to the commit. After a failed commit, the bundle that
  // the shelf has open no longer matches the card. The viewer must read the
  // bundle again. It must then show chapter 1, and chapter 2 when the reader
  // reaches it again.
  for (const int failed : bundleWrites) {
    Fixture fixture;
    fixture.EpubBook("book", "/books/book.epub", 3, 3, {0});
    fixture.Start();
    fixture.Settle();
    fixture.storage.failWriteAfter = failed;
    fixture.Go(Button::kDown);
    EXPECT_EQ(fixture.storage.writesFailed, 1) << "write " << failed;
    EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kNotImported) << "write " << failed;
    fixture.Go(Button::kUp);
    EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0") << "write " << failed << "\n" << fixture.AllLines();
    fixture.Go(Button::kDown);
    EXPECT_EQ(fixture.Where(), "chapter 2 at 0+0") << "write " << failed << "\n" << fixture.AllLines();
    EXPECT_EQ(fixture.StateOf("book", 1), ChapterState::kWhole) << "write " << failed;
  }
}

TEST(BookViewer, ImportsFirstTheChapterWhereABookWasLeft) {
  Fixture fixture;
  fixture.EpubBook("book", "/books/book.epub", 3, 12, {0, 1, 2});
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kRight);
  fixture.Go(Button::kRight);
  fixture.Go(Button::kDown);
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  ASSERT_EQ(fixture.LeftAt("book"), "chapter 3 at 5+0");
  EXPECT_EQ(fixture.viewer->ChaptersImported(), 0U);

  // The test makes the bundle again from the same EPUB, with no chapter
  // imported. The saved place still belongs to that EPUB, and the viewer
  // imports only the chapter at that place.
  fixture.Stop();
  fixture.EpubBook("book", "/books/book.epub", 3, 12);
  fixture.StartAgain();
  EXPECT_EQ(fixture.Where(), "chapter 3 at 5+0") << fixture.AllLines();
  EXPECT_EQ(fixture.viewer->ChaptersImported(), 1U);
  EXPECT_EQ(fixture.StateOf("book", 0), ChapterState::kNotImported);
  EXPECT_EQ(fixture.StateOf("book", 2), ChapterState::kWhole);
}

TEST(BookViewer, ShowsANoteForAChapterThatCannotBeImportedAndTriesAgainWhenItNextReachesIt) {
  Fixture fixture;
  fixture.EpubBook("book", "/books/book.epub", 3, 3, {0});
  // Remove the EPUB after the viewer has listed the books.
  fixture.Start();
  ASSERT_EQ(fixture.storage.Remove("/books/book.epub"), bn::core::StorageStatus::kOk);
  fixture.Settle();
  ASSERT_EQ(fixture.Where(), "chapter 1 at 0+0");

  fixture.Go(Button::kDown);
  EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kNotImported);
  EXPECT_EQ(fixture.viewer->Chapter(), 1U);
  EXPECT_EQ(fixture.viewer->WhyNotImported(), BookViewer::NotImported::kNoEpub);
  EXPECT_EQ(fixture.viewer->NoteTitle(), "Chapter 2 of 3 cannot be opened");
  EXPECT_EQ(fixture.viewer->NoteText(),
            "To open this chapter, the device needs the book's EPUB file, which is not on the memory card. Copy it "
            "back to the card to keep reading.");
  EXPECT_TRUE(fixture.Said("book: chapter 2: the viewer could not import it (its EPUB is not on the card)"));
  EXPECT_TRUE(fixture.Said("book: chapter 2: the note that it is not imported (its EPUB is not on the card)"));
  // Down goes past the note, as past any note. Up returns to chapter 2, and the
  // viewer tries the import again.
  fixture.Go(Button::kDown);
  EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kNotImported);
  EXPECT_EQ(fixture.viewer->Chapter(), 2U);
  fixture.Go(Button::kUp);
  EXPECT_EQ(fixture.viewer->Chapter(), 1U);
  EXPECT_EQ(fixture.LinesThatBegin("book: chapter 2 has not been imported").size(), 2U);
  fixture.Go(Button::kUp);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
  EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kNone);
  EXPECT_EQ(fixture.viewer->ChaptersImported(), 0U);
}

TEST(BookViewer, ShowsANoteForAChapterWhereItCannotOpenTheBundleToAddToIt) {
  Fixture fixture;
  fixture.EpubBook("book", "/books/book.epub", 3, 3, {0});
  fixture.Start();
  fixture.Settle();
  ASSERT_EQ(fixture.Where(), "chapter 1 at 0+0");
  // The test has the bundle open, and the card opens no file for writing that
  // is already open.
  const bn::core::FileHandle other =
      fixture.storage.Open(Fixture::BundleOf("book"), bn::core::OpenMode::kRead).value_or(bn::core::kNoFile);
  ASSERT_NE(other, bn::core::kNoFile);

  fixture.Go(Button::kDown);
  EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kNotImported);
  EXPECT_EQ(fixture.viewer->Chapter(), 1U);
  EXPECT_EQ(fixture.viewer->WhyNotImported(), BookViewer::NotImported::kFailed);
  EXPECT_EQ(fixture.viewer->NoteTitle(), "Chapter 2 of 3 cannot be opened");
  EXPECT_TRUE(fixture.Said("book: chapter 2: the viewer cannot open its bundle to add to it (failed)"))
      << fixture.AllLines();
  EXPECT_TRUE(fixture.Said("book: chapter 2: the viewer could not import it (the import failed)"));
  EXPECT_EQ(fixture.StateOf("book", 1), ChapterState::kNotImported);

  // After the test closes the bundle, the viewer imports the chapter when the
  // reader next reaches it.
  fixture.storage.Close(other);
  fixture.Go(Button::kUp);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
  fixture.Go(Button::kDown);
  EXPECT_EQ(fixture.Where(), "chapter 2 at 0+0") << fixture.AllLines();
  EXPECT_EQ(fixture.StateOf("book", 1), ChapterState::kWhole);
}

// Opens a book whose first chapter is imported, and presses Down to reach the
// second. Repeats this for each read of the card that the press causes. Each
// time, the card fails `count` reads in a row, beginning with that read. The
// files of the EPUB are spread out, so that the import reads the card. Calls
// `check` with the fixture and the number of reads before the failure. Returns
// how many of the runs had a failed read.
template <typename Check>
int FailEachReadOfImportingAChapter(int count, Check check) {
  int failed = 0;
  for (int after = 0; after < 1000; ++after) {
    Fixture fixture;
    fixture.storage.Put("/books/book.epub", bn::test::Epub(bn::test::SpreadOut(bn::test::BookOfChapters(3, 5))));
    fixture.EpubBook("book", "/books/book.epub", 3, 5, {0});
    fixture.Start();
    fixture.Settle();
    EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
    fixture.storage.failReadAfter = after;
    fixture.storage.failReadCount = count;
    fixture.Go(Button::kDown);
    fixture.storage.failReadAfter = -1;
    fixture.storage.failReadCount = 1;
    if (fixture.storage.readsFailed == 0) {
      break;  // The press causes no more reads than `after`.
    }
    ++failed;
    // After any failed read, the bundle must record nothing false about the
    // chapter.
    const ChapterState state = fixture.StateOf("book", 1);
    EXPECT_TRUE(state == ChapterState::kNotImported || state == ChapterState::kWhole)
        << "read " << after << ": " << bn::epub::ChapterStateName(state);
    check(fixture, after);
  }
  return failed;
}

TEST(BookViewer, ImportsAChapterAgainWhenTheCardFailsOneReadOfItsEpub) {
  int again = 0;
  FailEachReadOfImportingAChapter(1, [&](Fixture& fixture, int after) {
    if (!fixture.Said("book: chapter 2: the card failed a read, and the importer began the chapter again")) {
      return;  // The failed read was not part of the chapter's import.
    }
    ++again;
    EXPECT_EQ(fixture.Where(), "chapter 2 at 0+0") << "read " << after << "\n" << fixture.AllLines();
    EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kNone) << "read " << after;
    EXPECT_EQ(fixture.viewer->Lines().size(), 5U) << "read " << after;
    EXPECT_EQ(fixture.StateOf("book", 1), ChapterState::kWhole) << "read " << after;
    EXPECT_FALSE(fixture.Said("could not")) << "read " << after << "\n" << fixture.AllLines();
  });
  EXPECT_GE(again, 1);
}

TEST(BookViewer, ShowsANoteAndRecordsNothingAboutAChapterWhenTheCardFailsTwoReadsOfItsEpub) {
  int notes = 0;
  FailEachReadOfImportingAChapter(2, [&](Fixture& fixture, int after) {
    if (fixture.viewer->PageNote() != BookViewer::Note::kNotImported ||
        fixture.viewer->WhyNotImported() != BookViewer::NotImported::kCardFailed) {
      return;  // The failed reads were not part of the chapter's import.
    }
    ++notes;
    EXPECT_EQ(fixture.viewer->Chapter(), 1U) << "read " << after;
    EXPECT_EQ(fixture.viewer->NoteTitle(), "Chapter 2 of 3 cannot be opened");
    EXPECT_EQ(fixture.viewer->NoteText(),
              "The device could not read the book's EPUB file from the memory card. Open and close the menu to try "
              "again.");
    EXPECT_TRUE(
        fixture.Said("book: chapter 2: the viewer could not import it (the card failed to read the book: failed)"))
        << "read " << after << "\n"
        << fixture.AllLines();
    EXPECT_EQ(fixture.StateOf("book", 1), ChapterState::kNotImported) << "read " << after;

    // As the note states, the viewer tries again when the menu closes.
    EXPECT_TRUE(fixture.Choose({}));
    EXPECT_EQ(fixture.Where(), "chapter 2 at 0+0") << "read " << after << "\n" << fixture.AllLines();
    EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kNone) << "read " << after;
    EXPECT_EQ(fixture.StateOf("book", 1), ChapterState::kWhole) << "read " << after;
  });
  EXPECT_GE(notes, 1);
}

TEST(BookViewer, ShowsTheCardsNoteWhereTheCardFailsAsTheImporterOpensTheEpub) {
  int notes = 0;
  FailEachReadOfImportingAChapter(1, [&](Fixture& fixture, int after) {
    // The viewer must not report that the EPUB is missing or is another book.
    EXPECT_FALSE(fixture.Said("its EPUB is not on the card")) << "read " << after << "\n" << fixture.AllLines();
    if (fixture.viewer->PageNote() != BookViewer::Note::kNotImported ||
        fixture.viewer->WhyNotImported() != BookViewer::NotImported::kCardFailed) {
      return;
    }
    ++notes;
    // As the note states, the viewer tries again when the menu closes.
    EXPECT_TRUE(fixture.Choose({}));
    EXPECT_EQ(fixture.Where(), "chapter 2 at 0+0") << "read " << after << "\n" << fixture.AllLines();
    EXPECT_EQ(fixture.StateOf("book", 1), ChapterState::kWhole) << "read " << after;
  });
  EXPECT_GE(notes, 1);
}

TEST(BookViewer, ShowsTheCardsNoteForABookWhoseEpubTheCardFailsToReadAsTheViewerMakesItsBundle) {
  int notes = 0;
  for (int after = 0; after < 1000; ++after) {
    Fixture fixture;
    fixture.storage.Put("/books/book.epub", bn::test::Epub(bn::test::SpreadOut(bn::test::BookOfChapters(3, 5))));
    fixture.storage.failReadAfter = after;
    fixture.Start();
    fixture.Settle();
    fixture.storage.failReadAfter = -1;
    if (fixture.storage.readsFailed == 0) {
      break;  // The viewer opens the book with no more reads than `after`.
    }
    if (fixture.viewer->PageNote() != BookViewer::Note::kBookNotImported) {
      continue;
    }
    if (fixture.viewer->WhyNotImported() != BookViewer::NotImported::kCardFailed) {
      // The failed read was one of the new bundle, which the bundle's own code
      // reports.
      EXPECT_TRUE(fixture.Said("the importer cannot make the bundle")) << "read " << after << "\n"
                                                                       << fixture.AllLines();
      continue;
    }
    ++notes;
    EXPECT_EQ(fixture.viewer->NoteTitle(), "book cannot be opened");
    EXPECT_EQ(fixture.viewer->NoteText(),
              "The device could not read the book's EPUB file from the memory card. Open and close the menu to try "
              "again.");
    EXPECT_FALSE(fixture.storage.Has(Fixture::BundleOf("book"))) << "read " << after;
    EXPECT_TRUE(fixture.Choose({}));
    EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0") << "read " << after << "\n" << fixture.AllLines();
    EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kNone) << "read " << after;
  }
  EXPECT_GE(notes, 2);
}

TEST(BookViewer, SamplesOnlyAvailableHeapsAroundTheLoanToAnImport) {
  bn::test::FakeMemoryProbe probe;
  probe.heap = bn::core::HeapStats{.freeBytes = 80000, .largestFreeBlock = 30000, .lowestFreeBytes = 20000};
  Fixture fixture;
  fixture.giveUpMemory = true;
  fixture.EpubBook("book", "/books/book.epub", 2, 12, {0});
  fixture.Start();
  fixture.Settle();
  fixture.viewer->ObserveMemory(probe);
  fixture.Go(Button::kRight);
  ASSERT_EQ(fixture.Where(), "chapter 2 at 0+0");
  std::vector<std::string> expected;
  if (BN_TRACE_LEVEL >= 3) {
    for (const std::string_view point :
         {"before_release_pages", "after_release_pages", "importer_allocated", "before_restore", "restored"}) {
      expected.push_back("book: memory " + std::string(point) + " heap free=80000 largest=30000 low=20000");
    }
  }
  EXPECT_EQ(fixture.LinesThatBegin("book: memory "), expected);
  EXPECT_EQ(probe.heapReads, static_cast<int>(expected.size()));
}

TEST(BookViewer, KeepsSeparateAllocationsWhenTheImportBudgetExceedsTheWorkspace) {
  Fixture fixture;
  fixture.giveUpMemory = true;
  fixture.budget = bn::epub::kBudgetWithPsram;
  fixture.EpubBook("book", "/books/book.epub", 2, 12);
  fixture.Start();
  fixture.Settle();
  EXPECT_EQ(fixture.switcher->WorkspaceBytes(), 0U);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0") << fixture.AllLines();
  EXPECT_EQ(fixture.viewer->PagesGivenUp(), 1U);
}

TEST(BookViewer, FreesItsPagesMemoryToImportWhenToldToGiveItUpAndShowsNoNoteForAQuickImport) {
  // The test calls GiveUpMemoryToImport(), as the application does on a device
  // whose importer does not fit in memory beside the viewer.
  Fixture fixture;
  fixture.giveUpMemory = true;
  fixture.EpubBook("book", "/books/book.epub", 2, 12);
  fixture.Start();
  fixture.Settle();
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0") << fixture.AllLines();
  EXPECT_GT(fixture.switcher->WorkspaceBytes(), 0U);
  // The viewer frees the memory of its pages and keeps the memory of the panel.
  // The import takes less than a second, so the viewer shows no note before the
  // page.
  EXPECT_EQ(fixture.viewer->PagesGivenUp(), 1U);
  EXPECT_EQ(fixture.viewer->MemoryGivenUp(), 0U);
  EXPECT_TRUE(fixture.viewer->ImportTitle().empty());
  const std::size_t givenUp = SaidAt(fixture, "book: the viewer frees its pages' memory to import the chapter");
  const std::size_t imported = SaidAt(fixture, "book: chapter 1 imported in ");
  EXPECT_LT(givenUp, imported) << fixture.AllLines();
  EXPECT_LT(imported, fixture.Lines().size()) << fixture.AllLines();
  EXPECT_EQ(fixture.Refreshes().size(), 1U);
  fixture.Go(Button::kRight);
  EXPECT_EQ(fixture.Where(), "chapter 2 at 0+0");
  EXPECT_EQ(fixture.viewer->PagesGivenUp(), 2U);
  EXPECT_EQ(fixture.viewer->ChaptersImported(), 2U);
  // The panel shows only the chapter's first page, with a half refresh.
  const std::vector<RefreshMode> modes = fixture.Refreshes();
  ASSERT_EQ(modes.size(), 2U);
  EXPECT_EQ(modes[1], RefreshMode::kHalf);
  // The viewer lays out and draws pages as before.
  fixture.Go(Button::kDown);
  EXPECT_EQ(fixture.Where(), "chapter 2 at 5+0");
  EXPECT_EQ(fixture.viewer->Lines().size(), 5U);
}

TEST(BookViewer, ShowsTheImportNoteOnceTheImportHasTakenASecondWithItsPagesMemoryFreed) {
  Fixture fixture;
  fixture.giveUpMemory = true;
  fixture.EpubBook("book", "/books/book.epub", 2, 12, {0});
  fixture.Start();
  fixture.Settle();
  // Each reading of the clock advances it by a tenth of a second, so the import
  // takes seconds.
  fixture.clock.step = 100'000;
  fixture.Go(Button::kRight);
  EXPECT_EQ(fixture.Where(), "chapter 2 at 0+0");
  // The viewer draws the note with the memory of the panel, which it kept.
  EXPECT_EQ(fixture.viewer->ImportTitle(), "Preparing chapter 2 of 2");
  const std::size_t givenUp = SaidAt(fixture, "book: the viewer frees its pages' memory to import the chapter");
  const std::size_t noted = SaidAt(
      fixture, "book: chapter 2: importing it is taking a while: the viewer shows the note that it is being imported");
  EXPECT_LT(givenUp, noted) << fixture.AllLines();
  EXPECT_LT(noted, fixture.Lines().size()) << fixture.AllLines();
  EXPECT_EQ(fixture.viewer->PagesGivenUp(), 1U);
  EXPECT_EQ(fixture.viewer->MemoryGivenUp(), 0U);
  EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kNone);
  EXPECT_EQ(fixture.viewer->Lines().size(), 5U);
}

TEST(BookViewer, FreesAllItsMemoryAfterShowingTheNoteWhereTheImporterDoesNotFitBesideThePanel) {
  bn::test::FakeMemoryProbe probe;
  probe.heap = bn::core::HeapStats{.freeBytes = 30, .largestFreeBlock = 20, .lowestFreeBytes = 10};
  Fixture fixture;
  fixture.giveUpMemory = true;
  // No heap can provide this budget, so the importer fits neither beside the
  // memory of the panel nor in all the memory that the viewer can free. The
  // budget is far larger than the address space of any desktop, so the
  // allocation fails at once on each of them. macOS would grant a smaller
  // impossible size without backing it, and the importer would then fill that
  // memory with zeros until the system stopped it.
  constexpr std::size_t kNoHeapHasIt = std::size_t{1} << 62U;
  fixture.budget = bn::epub::MemoryBudget{.packageBytes = kNoHeapHasIt, .xmlBytes = 24576, .rulesBytes = 24576};
  fixture.EpubBook("book", "/books/book.epub", 2, 12, {0});
  fixture.Start();
  fixture.Settle();
  fixture.viewer->ObserveMemory(probe);
  fixture.Go(Button::kRight);
  if (BN_TRACE_LEVEL >= 3) {
    const auto lines = fixture.LinesThatBegin("book: memory ");
    ASSERT_EQ(lines.size(), 8U);
    EXPECT_TRUE(lines.at(2).starts_with("book: memory importer_failed "));
    EXPECT_TRUE(lines.at(3).starts_with("book: memory before_release_all "));
    EXPECT_TRUE(lines.at(4).starts_with("book: memory after_release_all "));
    EXPECT_TRUE(lines.at(5).starts_with("book: memory retry_failed "));
    EXPECT_TRUE(lines.back().starts_with("book: memory restored "));
  }
  // The viewer first frees the memory of its pages and tries the importer
  // beside the memory of the panel. It then shows the note, frees all its
  // memory, and tries again. Last, it shows the note that there is not enough
  // memory.
  const std::size_t pages = SaidAt(fixture, "book: the viewer frees its pages' memory to import the chapter");
  const std::size_t noted =
      SaidAt(fixture, "book: chapter 2: the viewer shows the note before it frees its memory to import the chapter");
  const std::size_t all = SaidAt(fixture, "book: the viewer frees all the memory it can to import the chapter");
  EXPECT_LT(pages, noted) << fixture.AllLines();
  EXPECT_LT(noted, all) << fixture.AllLines();
  EXPECT_LT(all, fixture.Lines().size()) << fixture.AllLines();
  EXPECT_EQ(fixture.viewer->PagesGivenUp(), 1U);
  EXPECT_EQ(fixture.viewer->MemoryGivenUp(), 1U);
  EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kNotImported);
  EXPECT_EQ(fixture.viewer->WhyNotImported(), BookViewer::NotImported::kNoMemory);
  // The viewer has allocated its memory again, and shows chapter 1 as before.
  fixture.Go(Button::kUp);
  EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kNone);
  EXPECT_EQ(fixture.viewer->Chapter(), 0U);
  EXPECT_FALSE(fixture.viewer->Lines().empty());
}

TEST(BookViewer, ReportsThatAChapterIsBeingImportedOnceTheImportHasTakenASecond) {
  Fixture fixture;
  fixture.EpubBook("book", "/books/book.epub", 2, 12, {0});
  fixture.Start();
  fixture.Settle();
  // Each reading of the clock advances it by a tenth of a second, so the import
  // takes seconds.
  fixture.clock.step = 100'000;
  fixture.Go(Button::kRight);
  EXPECT_EQ(fixture.Where(), "chapter 2 at 0+0");
  EXPECT_EQ(fixture.viewer->ImportTitle(), "Preparing chapter 2 of 2");
  EXPECT_TRUE(fixture.Said(
      "book: chapter 2: importing it is taking a while: the viewer shows the note that it is being imported"));
  EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kNone);
  EXPECT_EQ(fixture.viewer->Lines().size(), 5U);
}

TEST(BookViewer, ReturnsFromAFastImportForInputBeforeFinishingTheChapter) {
  bn::test::FakeInput input;
  Fixture fixture;
  fixture.EpubBook("book", "/books/book.epub", 2, 5, {0});
  fixture.Start();
  fixture.Settle();
  fixture.viewer->WatchInput(input);
  fixture.Press(Button::kDown);
  for (int turn = 0; turn < 100 && !fixture.viewer->Importing(); ++turn) {
    fixture.viewer->Tick();
  }
  ASSERT_TRUE(fixture.viewer->Importing());
  // The event arrives after the loop has emptied the input queue. Without it,
  // the viewer would import the whole small chapter in this turn.
  input.Press(Button::kUp, fixture.clock.now);
  fixture.viewer->Tick();
  ASSERT_TRUE(fixture.viewer->Importing());
  bn::core::InputEvent event{};
  ASSERT_TRUE(input.Next(event));
  fixture.viewer->OnInput(event);
  fixture.Settle();
  EXPECT_TRUE(fixture.Said("book: a press the other way cancels the chapter's import"));
  EXPECT_EQ(fixture.StateOf("book", 1), ChapterState::kNotImported);
  fixture.Go(Button::kDown);
  EXPECT_EQ(fixture.Where(), "chapter 2 at 0+0");
}

TEST(BookViewer, CancelsAChapterImportForAPressTheOtherWay) {
  Fixture fixture;
  // Each chapter has one page.
  fixture.EpubBook("book", "/books/book.epub", 2, 5, {0});
  fixture.Start();
  fixture.Settle();
  ASSERT_EQ(fixture.Where(), "chapter 1 at 0+0");
  const std::size_t shown = fixture.viewer->Shown();
  fixture.clock.step = 100'000;
  fixture.Press(Button::kDown);
  // Run the viewer until it has drawn the note that it is importing the
  // chapter.
  for (int turn = 0; turn < 1000 && fixture.viewer->ImportTitle().empty(); ++turn) {
    fixture.viewer->Tick();
  }
  ASSERT_TRUE(fixture.viewer->Importing());
  ASSERT_FALSE(fixture.viewer->ImportTitle().empty());
  fixture.Press(Button::kUp);
  fixture.Settle();
  EXPECT_FALSE(fixture.viewer->Importing());
  EXPECT_TRUE(fixture.Said("book: a press the other way cancels the chapter's import"));
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
  EXPECT_EQ(fixture.viewer->ChaptersImported(), 0U);
  EXPECT_EQ(fixture.StateOf("book", 1), ChapterState::kNotImported);
  // The panel showed the import's note, so the viewer shows the page again.
  EXPECT_EQ(fixture.viewer->Shown(), shown + 1);
  // The viewer imports the chapter when a press next reaches it.
  fixture.clock.step = SteppingClock{}.step;
  fixture.Go(Button::kDown);
  EXPECT_EQ(fixture.Where(), "chapter 2 at 0+0");
  EXPECT_EQ(fixture.viewer->ChaptersImported(), 1U);
}

TEST(BookViewer, SaysThatTheBookHasEndedWhereTheLastChapterItImportsHasNothingToShow) {
  std::vector<bn::test::BookFile> files = bn::test::BookOfChapters(2, 5);
  bn::test::EmptyChapter(files, 1);
  Fixture fixture;
  fixture.storage.Put("/books/book.epub", bn::test::Epub(files));
  fixture.EpubBook("book", "/books/book.epub", 2, 5, {0});
  fixture.Start();
  fixture.Settle();
  const std::vector<std::uint8_t> levels = fixture.display.shownLevels;
  const std::size_t shown = fixture.viewer->Shown();
  fixture.clock.step = 100'000;
  fixture.Press(Button::kRight);
  fixture.Settle();
  // The import lasted long enough for its note. The list at the end of the book
  // then replaces the note, and the page replaces that list.
  EXPECT_FALSE(fixture.viewer->ImportTitle().empty());
  EXPECT_TRUE(fixture.Said("book: nothing after chapter 1 to show")) << fixture.AllLines();
  EXPECT_TRUE(fixture.viewer->MenuOpen());
  EXPECT_EQ(fixture.viewer->Shown(), shown);
  fixture.Go(Button::kLeft);
  EXPECT_FALSE(fixture.viewer->MenuOpen());
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
  EXPECT_EQ(fixture.viewer->Shown(), shown + 1);
  EXPECT_TRUE(fixture.display.shownLevels == levels);
}

TEST(BookViewer, ShowsANoteWhereTheCardFailsAfterAnImportThatShowedItsNote) {
  // The panel shows the import's note in place of the page shown before it. The
  // viewer can read neither that page nor the chapter's first page.
  Fixture fixture;
  fixture.EpubBook("book", "/books/book.epub", 2, 5, {0});
  fixture.Start();
  fixture.Settle();
  fixture.clock.step = 100'000;
  fixture.Press(Button::kRight);
  for (int turn = 0; turn < 100000 && !fixture.Said("book: chapter 2 imported in "); ++turn) {
    fixture.display.busy = false;
    fixture.viewer->Tick();
  }
  ASSERT_TRUE(fixture.Said("book: chapter 2 imported in ")) << fixture.AllLines();
  ASSERT_FALSE(fixture.viewer->ImportTitle().empty());
  fixture.storage.failReads = true;
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kBookNotOpened) << fixture.AllLines();
  EXPECT_EQ(fixture.viewer->WhyNotOpened(), BookViewer::NotOpened::kPageNotRead);
}

TEST(BookViewer, ShowsThePageAgainWhenItCancelsAnImportThatFollowsOneWithANote) {
  // The second chapter has nothing to show, so the viewer continues with the
  // import of the third. The panel still shows the second chapter's note when
  // Left cancels that import.
  std::vector<bn::test::BookFile> files = bn::test::BookOfChapters(3, 5);
  bn::test::EmptyChapter(files, 1);
  Fixture fixture;
  fixture.storage.Put("/books/book.epub", bn::test::Epub(files));
  fixture.EpubBook("book", "/books/book.epub", 3, 5, {0});
  fixture.Start();
  fixture.Settle();
  const std::vector<std::uint8_t> levels = fixture.display.shownLevels;
  const std::size_t shown = fixture.viewer->Shown();
  fixture.clock.step = 100'000;
  fixture.Press(Button::kRight);
  for (int turn = 0; turn < 1000 && fixture.viewer->ImportTitle().empty(); ++turn) {
    fixture.display.busy = false;
    fixture.viewer->Tick();
  }
  ASSERT_FALSE(fixture.viewer->ImportTitle().empty()) << fixture.AllLines();
  // Left cancels the import of the third chapter before the viewer shows a note
  // for it.
  fixture.clock.step = SteppingClock{}.step;
  for (int turn = 0; turn < 100000 && !fixture.Said("book: chapter 3 has not been imported"); ++turn) {
    fixture.display.busy = false;
    fixture.viewer->Tick();
  }
  ASSERT_TRUE(fixture.viewer->Importing()) << fixture.AllLines();
  fixture.Press(Button::kLeft);
  fixture.Settle();
  EXPECT_TRUE(fixture.Said("book: a press the other way cancels the chapter's import")) << fixture.AllLines();
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
  EXPECT_EQ(fixture.viewer->Shown(), shown + 1);
  EXPECT_TRUE(fixture.display.shownLevels == levels);
}

TEST(BookViewer, CancelsAChapterImportToSleep) {
  Fixture fixture;
  fixture.EpubBook("book", "/books/book.epub", 2, 12, {0});
  fixture.Start();
  fixture.Settle();
  fixture.clock.step = 100'000;
  fixture.Press(Button::kRight);
  for (int turn = 0; turn < 1000 && !fixture.viewer->Importing(); ++turn) {
    fixture.viewer->Tick();
  }
  ASSERT_TRUE(fixture.viewer->Importing());
  fixture.viewer->Sleep();
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->CurrentState(), State::kAsleep);
  EXPECT_TRUE(fixture.Said("book: sleep cancels the chapter's import"));
  EXPECT_EQ(fixture.StateOf("book", 1), ChapterState::kNotImported);
  EXPECT_EQ(fixture.storage.OpenCount(), 1);  // The bundle, open for reading.
}

TEST(BookViewer, ShowsThePageShownAgainWhenAPressTheOtherWayAbandonsThePageAfterAnImport) {
  Fixture fixture;
  fixture.giveUpMemory = true;
  fixture.EpubBook("book", "/books/book.epub", 2, 12, {0});
  fixture.Start();
  fixture.Settle();
  ASSERT_EQ(fixture.Where(), "chapter 1 at 0+0");
  const std::vector<std::uint8_t> shown = fixture.display.shownLevels;
  // Right imports the next chapter, and the panel shows the import's note. Left
  // comes after the import, while the viewer looks for the chapter's first
  // page, one step in each turn.
  fixture.clock.step = 30000;
  fixture.Press(Button::kRight);
  for (int turn = 0; turn < 2000 && (!fixture.Said("book: chapter 2 imported in ") || fixture.viewer->Importing());
       ++turn) {
    fixture.display.busy = false;
    fixture.viewer->Tick();
  }
  ASSERT_TRUE(fixture.Said("book: chapter 2 imported in ")) << fixture.AllLines();
  fixture.Press(Button::kLeft);
  fixture.clock.step = 0;
  fixture.Settle();
  EXPECT_TRUE(fixture.Said("book: a press the other way abandons the pending page")) << fixture.AllLines();
  // The page shown before the press replaces the note on the panel.
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
  EXPECT_TRUE(fixture.display.shownLevels == shown);
  // The log line of the page reports only the time to show it again, and not
  // the time spent on the page that the press abandoned.
  const std::vector<std::string> pages = fixture.LinesThatBegin("book: chapter 1 at 0+0, ");
  ASSERT_EQ(pages.size(), 2U) << fixture.AllLines();
  EXPECT_TRUE(pages[1].ends_with(": opened 0 ms, paged 0 ms, drawn 0 ms")) << pages[1];
}

// ---- Books whose bundle the viewer makes ----

TEST(BookViewer, MakesTheBundleOfAnEpubThatHasNoneAsItOpensTheBook) {
  Fixture fixture;
  // Each chapter has one page.
  fixture.storage.Put("/books/book.epub", bn::test::Epub(bn::test::BookOfChapters(3, 5)));
  fixture.Start();
  fixture.Settle();
  ASSERT_EQ(fixture.CardBooks(), (std::vector<std::string>{"book.epub"}));
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0") << fixture.AllLines();
  EXPECT_EQ(fixture.viewer->Lines().size(), 5U);
  EXPECT_EQ(fixture.viewer->BooksMade(), 1U);
  EXPECT_EQ(fixture.viewer->ChaptersImported(), 1U);
  EXPECT_TRUE(fixture.Said("book: book.epub: no bundle yet: the viewer makes a bundle from its EPUB"));
  EXPECT_TRUE(fixture.Said("book: book.epub: the viewer makes its bundle from /books/book.epub"));
  EXPECT_TRUE(fixture.Said("book: book.epub: its bundle made in ")) << fixture.AllLines();
  EXPECT_TRUE(fixture.Said(" ms, of 3 documents, none imported yet"));
  EXPECT_EQ(fixture.StateOf("book", 0), ChapterState::kWhole);
  EXPECT_EQ(fixture.StateOf("book", 1), ChapterState::kNotImported);
  // The bundle records which program made it, and the EPUB's modification time
  // as the card records it.
  const bn::epub::BundleBook about = fixture.AboutOf("book");
  EXPECT_EQ(std::string(about.madeBy.data()), "book viewer");
  EXPECT_EQ(about.epubModified, fixture.storage.entries.at("/books/book.epub").modified);
  EXPECT_EQ(fixture.storage.OpenCount(), 1);  // The bundle, open for reading.

  // Down reaches the next chapter, and the viewer then imports it.
  fixture.Go(Button::kDown);
  EXPECT_EQ(fixture.Where(), "chapter 2 at 0+0");
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  // At the next start, the viewer opens the book where it was left, and does
  // not make its bundle again.
  fixture.StartAgain();
  EXPECT_EQ(fixture.Where(), "chapter 2 at 0+0");
  EXPECT_EQ(fixture.viewer->BooksMade(), 0U);
  EXPECT_FALSE(fixture.Said("could not")) << fixture.AllLines();
}

TEST(BookViewer, RebuildsABundleMadeUnderOtherImportRulesAndOpensItWhereItWasLeft) {
  Fixture fixture;
  fixture.EpubBook("book", "/books/book.epub", 3, 12, {0, 1, 2});
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kRight);
  fixture.Go(Button::kRight);
  fixture.Go(Button::kDown);
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  ASSERT_EQ(fixture.LeftAt("book"), "chapter 3 at 5+0");

  // A bundle of the same EPUB, whose chapters were all imported under the
  // previous text rules. Each has two paragraphs, where the EPUB has twelve.
  fixture.Stop();
  bn::epub::BundleBook older = fixture.AboutOf("book");
  ASSERT_EQ(older.textRules, bn::epub::kImportTextRules);
  ASSERT_EQ(older.importer, bn::epub::kImportVersion);
  older.textRules = static_cast<std::uint16_t>(bn::epub::kImportTextRules - 1);
  fixture.Book("book", {Short(2), Short(2), Short(2)}, 700, older);
  ASSERT_EQ(fixture.StateOf("book", 0), ChapterState::kWhole);
  fixture.StartAgain();
  EXPECT_EQ(fixture.Where(), "chapter 3 at 5+0") << fixture.AllLines();
  EXPECT_EQ(fixture.viewer->BooksMade(), 1U);
  EXPECT_EQ(fixture.viewer->ChaptersImported(), 1U);
  EXPECT_TRUE(fixture.Said("book: its bundle was made under text rules " +
                           std::to_string(bn::epub::kImportTextRules - 1) + " and import version " +
                           std::to_string(bn::epub::kImportVersion) + ", and the importer's are " +
                           std::to_string(bn::epub::kImportTextRules) + " and " +
                           std::to_string(bn::epub::kImportVersion) + "; the bundle must be made again"))
      << fixture.AllLines();
  EXPECT_TRUE(
      fixture.Said("book: book.epub: its bundle was made under other import rules: the viewer makes a bundle "
                   "from its EPUB"));
  // The new bundle records the importer's rules, and only the chapter shown is
  // imported.
  EXPECT_EQ(fixture.AboutOf("book").textRules, bn::epub::kImportTextRules);
  EXPECT_EQ(fixture.AboutOf("book").importer, bn::epub::kImportVersion);
  EXPECT_EQ(fixture.StateOf("book", 0), ChapterState::kNotImported);
  EXPECT_EQ(fixture.StateOf("book", 2), ChapterState::kWhole);

  // At the next start, the viewer does not make the bundle again.
  fixture.StartAgain();
  EXPECT_EQ(fixture.Where(), "chapter 3 at 5+0");
  EXPECT_EQ(fixture.viewer->BooksMade(), 0U);
}

TEST(BookViewer, KeepsOlderChaptersReadableWithoutAddingNewOnesWhenTheEpubReappears) {
  Fixture fixture;
  const std::string epub = Fixture::EpubOf("book");
  fixture.EpubBook("book", epub, 2, 3);
  bn::epub::BundleBook older = fixture.AboutOf("book");
  older.importer = static_cast<std::uint16_t>(bn::epub::kImportVersion - 1);
  bn::test::BookChapter missing;
  missing.imported = false;
  fixture.Book("book", {Short(3), missing}, 700, older);
  const auto bytes = fixture.storage.Contents(epub);
  const auto bundle = fixture.storage.Contents(Fixture::BundleOf("book"));

  // The card lists the EPUB, but the shelf cannot find it when it checks the
  // bundle.
  fixture.Start();
  ASSERT_EQ(fixture.storage.Remove(epub), bn::core::StorageStatus::kOk);
  fixture.Settle();
  ASSERT_EQ(fixture.Where(), "chapter 1 at 0+0");
  fixture.storage.Put(epub, bytes);
  fixture.Go(Button::kDown);
  ASSERT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kNotImported);
  EXPECT_EQ(fixture.viewer->WhyNotImported(), BookViewer::NotImported::kOtherRules);
  EXPECT_EQ(fixture.viewer->NoteText(), "Reopen this book from the library so the device can prepare it for reading.");
  EXPECT_EQ(fixture.viewer->ChaptersImported(), 0U);
  EXPECT_EQ(fixture.storage.Contents(Fixture::BundleOf("book")), bundle);
  fixture.Go(Button::kUp);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");

  // When the reader chooses the book again, the viewer makes its bundle again
  // and can import chapters.
  ASSERT_TRUE(fixture.Choose({"Library", "book"}));
  EXPECT_EQ(fixture.viewer->BooksMade(), 1U);
  fixture.Go(Button::kDown);
  EXPECT_EQ(fixture.Where(), "chapter 2 at 0+0") << fixture.AllLines();
  EXPECT_EQ(fixture.StateOf("book", 1), ChapterState::kWhole);
}

TEST(BookViewer, RebuildsABundleOfAnotherVersionFromItsEpubAndOpensItWhereItWasLeft) {
  Fixture fixture;
  fixture.EpubBook("book", "/books/book.epub", 3, 12, {0, 1, 2});
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kRight);
  fixture.Go(Button::kRight);
  fixture.Go(Button::kDown);
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  ASSERT_EQ(fixture.LeftAt("book"), "chapter 3 at 5+0");

  // The bundle has another version of the format. The EPUB was copied to the
  // card again, so the card records another modification time for it than the
  // bundle and the place file do.
  fixture.Stop();
  fixture.OtherVersion("book");
  fixture.storage.entries.at("/books/book.epub").modified += 510;
  fixture.StartAgain();
  EXPECT_EQ(fixture.Where(), "chapter 3 at 5+0") << fixture.AllLines();
  EXPECT_EQ(fixture.viewer->BooksMade(), 1U);
  EXPECT_EQ(fixture.viewer->ChaptersImported(), 1U);
  EXPECT_TRUE(
      fixture.Said("book: book.epub: the viewer cannot use its bundle (unsupported version): the viewer makes a bundle "
                   "from its EPUB"));
  EXPECT_TRUE(fixture.Said("book: where it was left: chapter 3 at 5+0"));
  EXPECT_EQ(fixture.StateOf("book", 0), ChapterState::kNotImported);
  EXPECT_EQ(fixture.StateOf("book", 2), ChapterState::kWhole);
}

TEST(BookViewer, RebuildsTheBundleWhereItsEpubHasChanged) {
  Fixture fixture;
  fixture.EpubBook("book", "/books/book.epub", 2, 5, {0, 1});
  // Put another book, of four chapters, in its place.
  fixture.storage.Put("/books/book.epub", bn::test::Epub(bn::test::BookOfChapters(4, 5)));
  fixture.Start();
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->BooksMade(), 1U);
  EXPECT_TRUE(
      fixture.Said("book: book.epub: its EPUB has changed since its bundle was made: the viewer makes a bundle from "
                   "its EPUB"))
      << fixture.AllLines();
  for (int chapter = 0; chapter < 3; ++chapter) {
    fixture.Go(Button::kRight);
  }
  EXPECT_EQ(fixture.Where(), "chapter 4 at 0+0");
  EXPECT_EQ(fixture.viewer->ChaptersImported(), 4U);
}

TEST(BookViewer, RebuildsABundleWithATableThatDoesNotMatchItsChecksum) {
  Fixture fixture;
  fixture.EpubBook("book", "/books/book.epub", 3, 5, {0, 1});
  // Flip one bit of the checksum that the bundle records for the third
  // chapter's file in the EPUB. With that checksum, the importer would find
  // that the file does not match, and would permanently record the chapter as
  // cut short.
  ASSERT_TRUE(bn::test::FlipTableBit(fixture.storage, Fixture::BundleOf("book"), bn::epub::BundleTable::kSpine,
                                     (2 * bn::epub::kBundleFileBytes) + 12));
  fixture.Start();
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->BooksMade(), 1U);
  EXPECT_TRUE(
      fixture.Said("book: the spine table of its bundle does not match its checksum; the bundle must be made again"))
      << fixture.AllLines();
  EXPECT_TRUE(
      fixture.Said("book: book.epub: the viewer cannot use its bundle (damaged): the viewer makes a bundle from its "
                   "EPUB"));
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
  fixture.Go(Button::kRight);
  fixture.Go(Button::kRight);
  EXPECT_EQ(fixture.Where(), "chapter 3 at 0+0");
  EXPECT_EQ(fixture.StateOf("book", 2), ChapterState::kWhole);
}

TEST(BookViewer, TellsTheReaderToMakeRoomWhenTheCardIsFull) {
  // A book with its first chapter imported, on a full card.
  Fixture fixture;
  fixture.EpubBook("book", "/books/book.epub", 3, 5, {0});
  fixture.Start();
  fixture.Settle();
  ASSERT_TRUE(fixture.viewer->HasPage());
  fixture.storage.failWrites = bn::core::StorageStatus::kNoSpace;
  fixture.Go(Button::kRight);
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->WhyNotImported(), BookViewer::NotImported::kCardFull);
  EXPECT_EQ(fixture.viewer->NoteTitle(), "Chapter 2 of 3 cannot be opened");
  EXPECT_EQ(fixture.viewer->NoteText(),
            "The memory card is full. To open this chapter, delete files that you no longer need from the card.");
  EXPECT_TRUE(fixture.Said("book: chapter 2: the viewer could not import it (the card is full: "))
      << fixture.AllLines();

  // After the card has room again, the viewer imports the chapter when the menu
  // closes.
  fixture.storage.failWrites = bn::core::StorageStatus::kOk;
  fixture.Go(Button::kConfirm);
  fixture.Go(Button::kBack);
  fixture.Settle();
  EXPECT_EQ(fixture.Where(), "chapter 2 at 0+0");

  // A book without a bundle, on a full card.
  Fixture full;
  full.storage.Put("/books/new.epub", bn::test::Epub(bn::test::BookOfChapters(2, 5)));
  full.storage.failWrites = bn::core::StorageStatus::kNoSpace;
  full.Start();
  full.Settle();
  EXPECT_EQ(full.viewer->PageNote(), BookViewer::Note::kBookNotImported);
  EXPECT_EQ(full.viewer->WhyNotImported(), BookViewer::NotImported::kCardFull);
  EXPECT_EQ(full.viewer->NoteTitle(), "new cannot be opened");
  EXPECT_EQ(full.viewer->NoteText(),
            "The memory card is full. To open this book, delete files that you no longer need from the card.");

  // A book without a bundle, on a card with no room for the folder of bundles.
  Fixture noFolder;
  const std::string bundles(bn::reader::kBundleFolder);
  noFolder.storage.entries.erase(bundles);
  noFolder.storage.refusedDirectory = bundles;
  noFolder.storage.refusedDirectoryStatus = bn::core::StorageStatus::kNoSpace;
  noFolder.storage.Put("/books/new.epub", bn::test::Epub(bn::test::BookOfChapters(2, 5)));
  noFolder.Start();
  noFolder.Settle();
  EXPECT_EQ(noFolder.viewer->PageNote(), BookViewer::Note::kBookNotImported);
  EXPECT_EQ(noFolder.viewer->WhyNotImported(), BookViewer::NotImported::kCardFull);
  EXPECT_FALSE(noFolder.storage.Has(bundles));
  EXPECT_TRUE(noFolder.Said("book: the viewer could not create /.biblionaut/bundles (no space)"))
      << noFolder.AllLines();
}

TEST(BookViewer, ShowsANoteForABookThatCannotBeImportedAndTriesAgainWhenTheMenuCloses) {
  Fixture fixture;
  // A ZIP file without a package.
  fixture.storage.Put("/books/a-book.epub", bn::test::Epub({{.name = "a.txt", .contents = "xx"}}));
  fixture.Book("b-book", {Short(3)});
  fixture.Start();
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kBookNotImported);
  EXPECT_FALSE(fixture.viewer->HasPage());
  EXPECT_EQ(fixture.viewer->WhyNotImported(), BookViewer::NotImported::kFailed);
  EXPECT_EQ(fixture.viewer->NoteTitle(), "a-book cannot be opened");
  EXPECT_EQ(fixture.viewer->NoteText(), "Something went wrong while preparing it from its EPUB file.");
  EXPECT_FALSE(fixture.viewer->Glyphs().empty());
  EXPECT_TRUE(fixture.Said("book: a-book.epub: the viewer could not make its bundle (the import failed: "))
      << fixture.AllLines();
  EXPECT_TRUE(fixture.Said("book: a-book.epub: the note that it could not be imported (the import failed)"));
  EXPECT_FALSE(fixture.storage.Has(Fixture::BundleOf("a-book")));
  EXPECT_EQ(fixture.viewer->Shown(), 1U);
  // The buttons that turn pages and change chapters do nothing.
  fixture.Go(Button::kDown);
  fixture.Go(Button::kRight);
  EXPECT_EQ(fixture.viewer->Shown(), 1U);
  // The viewer tries again when the menu closes on the note.
  fixture.Go(Button::kConfirm);
  ASSERT_TRUE(fixture.viewer->MenuOpen());
  fixture.Go(Button::kBack);
  EXPECT_FALSE(fixture.viewer->MenuOpen());
  EXPECT_EQ(fixture.LinesThatBegin("book: a-book.epub: no bundle yet").size(), 2U);
  EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kBookNotImported);
  ASSERT_TRUE(fixture.Choose({"Library", "b-book"}));
  EXPECT_TRUE(fixture.viewer->HasPage());
  EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kNone);
  EXPECT_EQ(fixture.viewer->BooksMade(), 0U);
}

TEST(BookViewer, ShowsThatABookIsTooLargeWhereItsPackageNeedsMoreMemoryThanTheImporterHas) {
  Fixture fixture;
  // The package reader keeps the list of a book's documents in the memory that
  // it shares with the table of rules. Here, that memory has room for 8 of the
  // book's 12 documents.
  fixture.budget = bn::epub::MemoryBudget{.packageBytes = 64, .xmlBytes = 24576, .rulesBytes = 64};
  fixture.storage.Put("/books/a-large-book.epub", bn::test::Epub(bn::test::BookOfChapters(12, 5)));
  fixture.Start();
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kBookNotImported);
  EXPECT_EQ(fixture.viewer->WhyNotImported(), BookViewer::NotImported::kTooLarge);
  EXPECT_EQ(fixture.viewer->NoteTitle(), "a-large-book cannot be opened");
  EXPECT_EQ(fixture.viewer->NoteText(), "This book is too large for this device to open.");
  EXPECT_TRUE(
      fixture.Said("book: a-large-book.epub: the viewer could not make its bundle (the book is too large for "
                   "the importer's memory: the importer cannot read the book's package, no memory)"))
      << fixture.AllLines();
}

TEST(BookViewer, ShowsThatABookIsTooLargeWhereItsPathsNeedMoreMemoryThanTheImporterHasToImportAChapter) {
  Fixture fixture;
  fixture.giveUpMemory = true;  // The importer uses the memory of the pages.
  // The test makes the bundle, with only the first chapter imported.
  fixture.storage.Put("/books/book.epub", bn::test::Epub(bn::test::BookOfTooManyPaths(2)));
  fixture.EpubBook("book", "/books/book.epub", 2, 12, {0});
  fixture.Start();
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kNone);
  fixture.Go(Button::kRight);
  EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kNotImported);
  EXPECT_EQ(fixture.viewer->WhyNotImported(), BookViewer::NotImported::kTooLarge);
  EXPECT_EQ(fixture.viewer->NoteTitle(), "Chapter 2 of 3001 cannot be opened");
  EXPECT_EQ(fixture.viewer->NoteText(), "This book is too large for this device to prepare its chapters.");
  EXPECT_TRUE(
      fixture.Said("book: chapter 2: the viewer could not import it (the book is too large for the "
                   "importer's memory: the importer cannot open its bundle to add chapters, no memory to keep the "
                   "book's paths)"))
      << fixture.AllLines();
}

TEST(BookViewer, ShowsANoteForABundleOfAnotherVersionWhoseEpubIsNotOnTheCardAndRebuildsItOnceTheEpubIsBack) {
  Fixture fixture;
  fixture.EpubBook("book", "/books/book.epub", 2, 5, {0, 1});
  fixture.OtherVersion("book");
  const std::vector<std::uint8_t> epub = fixture.storage.Contents("/books/book.epub");
  // Remove the EPUB after the viewer has listed the books.
  fixture.Start();
  ASSERT_EQ(fixture.storage.Remove("/books/book.epub"), bn::core::StorageStatus::kOk);
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kBookNotImported);
  EXPECT_EQ(fixture.viewer->WhyNotImported(), BookViewer::NotImported::kNoEpub);
  EXPECT_EQ(fixture.viewer->NoteTitle(), "book cannot be opened");
  EXPECT_EQ(fixture.viewer->NoteText(),
            "To open this book, the device needs to prepare it again from its EPUB file, which is not on the memory "
            "card. Copy it back to the card to read this book.");
  EXPECT_TRUE(fixture.Said("book: book.epub: the viewer could not make its bundle (its EPUB is not on the card)"))
      << fixture.AllLines();
  // The viewer does not change the bundle.
  EXPECT_TRUE(fixture.storage.Has(Fixture::BundleOf("book")));

  // After the EPUB is back, the viewer makes the bundle again when the menu
  // closes on the note.
  fixture.storage.Put("/books/book.epub", epub);
  fixture.Go(Button::kConfirm);
  fixture.Go(Button::kBack);
  EXPECT_EQ(fixture.viewer->BooksMade(), 1U);
  EXPECT_TRUE(fixture.Said("book: book.epub: the viewer makes its bundle from /books/book.epub"));
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
  EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kNone);
}

TEST(BookViewer, ReportsThatABookIsBeingImportedOnceMakingItsBundleHasTakenASecond) {
  Fixture fixture;
  fixture.storage.Put("/books/book.epub", bn::test::Epub(bn::test::BookOfChapters(40, 5)));
  // Each reading of the clock advances it by a tenth of a second.
  fixture.clock.step = 100'000;
  fixture.Start();
  for (int turn = 0; turn < 10000 && fixture.viewer->ImportTitle().empty(); ++turn) {
    fixture.display.busy = false;
    fixture.switcher->Tick();
  }
  const std::string title = fixture.viewer->ImportTitle();
  // The note names the book once the importer has read its package.
  EXPECT_TRUE(title == "Preparing the book" || title == "Preparing Chapters") << title;
  EXPECT_TRUE(fixture.Said(
      "book: book.epub: making its bundle is taking a while: the viewer shows the note that it is being made"));
  fixture.Settle();
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
  EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kNone);
  EXPECT_EQ(fixture.viewer->BooksMade(), 1U);
}

TEST(BookViewer, CancelsMakingABundleToSleepAndLeavesNoneHalfMade) {
  Fixture fixture;
  fixture.storage.Put("/books/book.epub", bn::test::Epub(bn::test::BookOfChapters(40, 5)));
  fixture.clock.step = 100'000;
  fixture.Start();
  for (int turn = 0; turn < 10000 && !fixture.storage.Has(Fixture::BundleOf("book")); ++turn) {
    fixture.display.busy = false;
    fixture.switcher->Tick();
  }
  ASSERT_TRUE(fixture.viewer->Importing());
  ASSERT_TRUE(fixture.storage.Has(Fixture::BundleOf("book")));
  fixture.viewer->Sleep();
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->CurrentState(), State::kAsleep);
  EXPECT_TRUE(fixture.Said("book: sleep cancels the bundle being made")) << fixture.AllLines();
  EXPECT_TRUE(fixture.Said("book: book.epub: the viewer removes the unfinished bundle (ok)"));
  EXPECT_FALSE(fixture.storage.Has(Fixture::BundleOf("book")));
  EXPECT_EQ(fixture.viewer->BooksMade(), 0U);
  EXPECT_EQ(fixture.storage.OpenCount(), 0);
}

TEST(BookViewer, FreesItsPagesMemoryToMakeABundleWhenToldToGiveItUpAndShowsNoNoteForAQuickOne) {
  // The test calls GiveUpMemoryToImport(), as the application does on a device
  // whose importer does not fit in memory beside the viewer.
  Fixture fixture;
  fixture.giveUpMemory = true;
  fixture.storage.Put("/books/book.epub", bn::test::Epub(bn::test::BookOfChapters(2, 12)));
  fixture.Start();
  fixture.Settle();
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0") << fixture.AllLines();
  // The viewer frees the memory of its pages once for the bundle and once for
  // its first chapter, and keeps the memory of the panel. Both take less than a
  // second, so the viewer shows no note.
  EXPECT_EQ(fixture.viewer->PagesGivenUp(), 2U);
  EXPECT_EQ(fixture.viewer->MemoryGivenUp(), 0U);
  const std::size_t givenUp = SaidAt(fixture, "book: the viewer frees its pages' memory to make the book's bundle");
  const std::size_t made = SaidAt(fixture, "book: book.epub: its bundle made in ");
  EXPECT_LT(givenUp, made) << fixture.AllLines();
  EXPECT_LT(made, fixture.Lines().size()) << fixture.AllLines();
  EXPECT_TRUE(fixture.Said("book: the viewer frees its pages' memory to import the chapter"));
  EXPECT_TRUE(fixture.viewer->ImportTitle().empty());
  EXPECT_EQ(fixture.Refreshes().size(), 1U) << fixture.AllLines();
  EXPECT_EQ(fixture.viewer->Lines().size(), 5U);
  fixture.Go(Button::kDown);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 5+0");
}

}  // namespace
