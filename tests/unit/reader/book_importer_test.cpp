#include "books/book_importer.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <random>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "books/workspace.h"
#include "bundle_builder.h"
#include "core/block_file.h"
#include "core/storage.h"
#include "epub/bundle.h"
#include "epub/chapter_import.h"
#include "epub/import_sources.h"
#include "epub/memory_budget.h"
#include "epub/package.h"
#include "job_fakes.h"
#include "reader/workspace_sizes.h"
#include "storage_fakes.h"
#include "test_books.h"

namespace {

using bn::core::BlockFile;
using bn::core::OpenMode;
using bn::core::StorageStatus;
using bn::epub::Bundle;
using bn::epub::BundleChapter;
using bn::epub::BundleStatus;
using bn::epub::ChapterState;
using bn::epub::kBudgetWithoutPsram;
using bn::reader::BookImporter;
using bn::test::BookOfEveryKind;
using bn::test::BookOfManyFiles;
using bn::test::Epub;
using bn::test::FakeStorage;
using Bytes = std::vector<std::uint8_t>;
using State = BookImporter::State;
using Failure = BookImporter::Failure;

constexpr std::string_view kBook = "/books/a.epub";
constexpr std::string_view kBundle = "/imported/a.bundle";
constexpr std::size_t kChapters = 5;  // Of BookOfEveryKind().

// A card with the book on it, and a folder for its bundle.
struct Card {
  explicit Card(const std::vector<bn::test::BookFile>& book = BookOfEveryKind(40)) {
    EXPECT_EQ(storage.Start(), StorageStatus::kOk);
    storage.Put(std::string(kBook), Epub(book));
    storage.Put("/imported/.keep", {});
  }
  FakeStorage storage;
};

// The book with its files spread out, so that the importer reads the card for
// each file that it opens.
std::vector<bn::test::BookFile> BookSpreadOut() { return bn::test::SpreadOut(BookOfEveryKind(40)); }

// Runs steps until there is no more work; returns how many it ran.
std::size_t StepThrough(BookImporter& importer) {
  std::size_t steps = 0;
  while (importer.Step()) {
    ++steps;
    EXPECT_LT(steps, 1'000'000U);
    if (steps >= 1'000'000U) {
      break;
    }
  }
  return steps;
}

// Opens the book and builds its bundle.
void MakeBundle(BookImporter& importer) {
  ASSERT_TRUE(importer.OpenBook(kBook));
  StepThrough(importer);
  ASSERT_EQ(importer.CurrentState(), State::kBookOpen);
  ASSERT_TRUE(importer.BeginBundle(kBundle, 7, "a test"));
  StepThrough(importer);
  ASSERT_EQ(importer.CurrentState(), State::kBookOpen);
}

// Imports `chapter` into the bundle that is open for adding, and commits it.
void ImportChapter(BookImporter& importer, std::size_t chapter) {
  ASSERT_TRUE(importer.BeginChapter(chapter));
  StepThrough(importer);
  ASSERT_EQ(importer.CurrentState(), State::kAdding) << BookImporter::FailureName(importer.Failed());
}

// The bundle's records, and each chapter's segment, as code that only reads the
// bundle would find them.
struct Read {
  bool opened = false;
  std::vector<BundleChapter> records;
  std::vector<Bytes> segments;
};

Read ReadBundle(FakeStorage& storage) {
  Read read;
  alignas(4) std::array<std::uint8_t, 4096> fileBuffer{};
  alignas(4) std::array<std::uint8_t, 4096> page{};
  BlockFile file{fileBuffer};
  Bundle bundle{page};
  if (file.Open(storage, kBundle, OpenMode::kRead) != StorageStatus::kOk || bundle.Open(file) != BundleStatus::kOk) {
    return read;
  }
  read.opened = true;
  const Bytes& bytes = storage.Contents(std::string(kBundle));
  for (std::size_t chapter = 0; chapter < bundle.Book().documents; ++chapter) {
    const std::expected<BundleChapter, BundleStatus> record = bundle.ReadChapter(chapter);
    if (!record) {
      ADD_FAILURE() << "a chapter's record could not be read";
      return read;
    }
    read.records.push_back(*record);
    const auto segment = std::span(bytes).subspan(record->segmentOffset, record->segmentBytes);
    read.segments.emplace_back(segment.begin(), segment.end());
  }
  return read;
}

// A record as it would be wherever its segment lay in the file.
BundleChapter Placeless(BundleChapter record) {
  record.segmentOffset = 0;
  return record;
}

// The result of importing every chapter in order.
Read InOrder() {
  Card card;
  BookImporter importer(card.storage, kBudgetWithoutPsram);
  MakeBundle(importer);
  EXPECT_TRUE(importer.BeginAdding(kBundle));
  StepThrough(importer);
  for (std::size_t chapter = 0; chapter < kChapters; ++chapter) {
    ImportChapter(importer, chapter);
  }
  importer.Close();
  return ReadBundle(card.storage);
}

TEST(BookImporter, ReadsAheadOnlyForLargeTextAndWritesTheSameBundle) {
  const auto book = BookOfEveryKind(750);
  Card reference(book);
  Card actual(book);
  bn::test::ControlledJobs jobs;
  BookImporter serial(reference.storage, kBudgetWithoutPsram);
  BookImporter parallel(actual.storage, kBudgetWithoutPsram);
  parallel.UseJobs(jobs);
  for (auto* importer : {&serial, &parallel}) {
    MakeBundle(*importer);
    ASSERT_TRUE(importer->BeginAdding(kBundle));
    StepThrough(*importer);
    for (std::size_t chapter = 0; chapter < kChapters; ++chapter) {
      if (chapter == 4) {
        EXPECT_EQ(jobs.submitted, 0U);
      }
      ImportChapter(*importer, chapter);
    }
    EXPECT_EQ(importer->Record().state, ChapterState::kWhole);
    importer->Close();
  }
  EXPECT_GT(jobs.submitted, 8U);
  EXPECT_EQ(reference.storage.Contents(std::string(kBundle)), actual.storage.Contents(std::string(kBundle)));
}

TEST(BookImporter, CancelsReadAheadBeforeReusingTheWindow) {
  Card card(BookOfEveryKind(750));
  bn::test::ControlledJobs jobs;
  BookImporter importer(card.storage, kBudgetWithoutPsram);
  importer.UseJobs(jobs);
  MakeBundle(importer);
  ASSERT_TRUE(importer.BeginAdding(kBundle));
  StepThrough(importer);
  ASSERT_TRUE(importer.BeginChapter(4));
  while (jobs.submitted < 2) {
    ASSERT_TRUE(importer.Step());
  }
  importer.CloseBundle();
  EXPECT_EQ(jobs.canceled, 1U);
  ASSERT_TRUE(importer.BeginAdding(kBundle));
  StepThrough(importer);
  ImportChapter(importer, 4);
  EXPECT_EQ(importer.Record().state, ChapterState::kWhole);
  EXPECT_EQ(importer.Record().blocks, 750U);
}

TEST(BookImporter, SplitDeliveryAndWorkerPreserveAnEarlyStopAndThenTheWholeChapter) {
  const auto book = BookOfEveryKind(750);
  Card reference(book);
  Card actual(book);
  bn::test::ControlledJobs jobs;
  BookImporter serial(reference.storage, kBudgetWithoutPsram);
  BookImporter parallel(actual.storage, kBudgetWithoutPsram);
  parallel.UseJobs(jobs);
  parallel.SplitBatches();
  for (auto* importer : {&serial, &parallel}) {
    MakeBundle(*importer);
    ASSERT_TRUE(importer->BeginAdding(kBundle));
    StepThrough(*importer);
    ASSERT_TRUE(importer->BeginChapter(4, {.characters = 350, .documentBytes = 0, .id = {}}));
    StepThrough(*importer);
    ASSERT_EQ(importer->Record().state, ChapterState::kStarted);
    ImportChapter(*importer, 4);
    EXPECT_EQ(importer->Record().state, ChapterState::kWhole);
    importer->Close();
  }
  EXPECT_GT(jobs.canceled, 0U);
  EXPECT_EQ(reference.storage.Contents(std::string(kBundle)), actual.storage.Contents(std::string(kBundle)));
}

TEST(BookImporter, ReplaysLargeTagsAndDefaultAttributesAndHandlesReversedLists) {
  for (unsigned kind = 0; kind < 4; ++kind) {
    SCOPED_TRACE(kind);
    auto book = BookOfEveryKind(750);
    for (auto& file : book) {
      if (file.name != "OPS/text/notes.xhtml") {
        continue;
      }
      auto& xml = file.contents;
      if (kind == 0) {
        xml.insert(xml.find("<html"), "<!DOCTYPE html [<!ATTLIST p lang CDATA 'en'>]>");
      } else if (kind == 1) {
        xml.insert(xml.find("</body>"), "<p title='" + std::string(5100, 't') + "'>Tail</p>");
      } else if (kind == 2) {
        xml.insert(xml.find("</body>"), "<ol reversed='reversed'><li>two</li><li>one</li></ol>");
      } else {
        xml.insert(xml.find("</body>"), "<i a='1' a='2'>broken</i>");
      }
    }
    Card reference(book);
    Card actual(book);
    bn::test::ControlledJobs jobs;
    BookImporter serial(reference.storage, bn::epub::kBudgetWithPsram);
    BookImporter parallel(actual.storage, bn::epub::kBudgetWithPsram);
    parallel.UseJobs(jobs);
    parallel.SplitBatches();
    for (auto* importer : {&serial, &parallel}) {
      MakeBundle(*importer);
      ASSERT_TRUE(importer->BeginAdding(kBundle));
      StepThrough(*importer);
      ImportChapter(*importer, 4);
      EXPECT_EQ(importer->Record().state, kind == 3 ? ChapterState::kCutShort : ChapterState::kWhole);
      EXPECT_FALSE(importer->ChapterBegunAgain());
      importer->Close();
    }
    ASSERT_GT(jobs.submitted, 0U);
    EXPECT_EQ(reference.storage.Contents(std::string(kBundle)), actual.storage.Contents(std::string(kBundle)));
  }
}

TEST(BookImporter, RestartsAfterACardFailureDuringReadAhead) {
  // More than a buffer of compressed bytes, so the next card read
  // after the first job refills the same entry.
  auto files = BookOfEveryKind();
  std::mt19937 random(42);  // NOLINT(bugprone-random-generator-seed): reproducible card reads.
  std::string text;
  for (int i = 0; i < 500; ++i) {
    text += "<p>";
    for (int word = 0; word < 10; ++word) {
      text += std::to_string(random()) + " ";
    }
    text += "</p>";
  }
  for (auto& file : files) {
    if (file.name == "OPS/text/one.xhtml") {
      file.contents = bn::test::BookDocument(text);
    }
  }
  Card card(files);
  bn::test::ControlledJobs jobs;
  BookImporter importer(card.storage, kBudgetWithoutPsram);
  importer.UseJobs(jobs);
  MakeBundle(importer);
  ASSERT_TRUE(importer.BeginAdding(kBundle));
  StepThrough(importer);
  ASSERT_TRUE(importer.BeginChapter(0));
  while (jobs.submitted == 0) {
    ASSERT_TRUE(importer.Step());
  }
  card.storage.failReadAfter = 0;
  StepThrough(importer);
  ASSERT_EQ(card.storage.readsFailed, 1);
  ASSERT_EQ(importer.CurrentState(), State::kAdding);
  EXPECT_TRUE(importer.ChapterBegunAgain());
  EXPECT_EQ(importer.Record().state, ChapterState::kWhole);
  EXPECT_EQ(importer.Record().blocks, 500U);
}

TEST(BookImporter, BuildsABundleAndImportsEveryChapter) {
  const Read read = InOrder();
  ASSERT_TRUE(read.opened);
  ASSERT_EQ(read.records.size(), kChapters);
  EXPECT_EQ(read.records[0].state, ChapterState::kWhole);
  EXPECT_EQ(read.records[1].state, ChapterState::kRefused);
  EXPECT_EQ(read.records[2].state, ChapterState::kCutShort);
  EXPECT_EQ(read.records[3].state, ChapterState::kNotDocument);
  EXPECT_EQ(read.records[4].state, ChapterState::kWhole);
  EXPECT_EQ(read.records[4].blocks, 40U);
}

TEST(BookImporter, ImportsTheChaptersInAnyOrderTheCallerRequests) {
  const Read inOrder = InOrder();
  ASSERT_EQ(inOrder.records.size(), kChapters);

  // The last chapter first, as when the book viewer opens a book at its saved
  // place and imports the chapters before it afterward.
  Card card;
  BookImporter importer(card.storage, kBudgetWithoutPsram);
  MakeBundle(importer);
  ASSERT_TRUE(importer.BeginAdding(kBundle));
  StepThrough(importer);
  for (std::size_t chapter = kChapters; chapter-- > 0;) {
    ImportChapter(importer, chapter);
  }
  importer.Close();
  const Read read = ReadBundle(card.storage);
  ASSERT_TRUE(read.opened);
  ASSERT_EQ(read.records.size(), kChapters);
  for (std::size_t chapter = 0; chapter < kChapters; ++chapter) {
    EXPECT_EQ(Placeless(read.records[chapter]), Placeless(inOrder.records[chapter])) << "chapter " << chapter;
    EXPECT_EQ(read.segments[chapter], inOrder.segments[chapter]) << "chapter " << chapter;
  }
  // The last chapter went first.
  EXPECT_LT(read.records[4].segmentOffset, read.records[0].segmentOffset);
}

TEST(BookImporter, AddsToABundleBuiltEarlier) {
  const Read inOrder = InOrder();
  ASSERT_EQ(inOrder.records.size(), kChapters);
  Card card;
  {
    BookImporter maker(card.storage, kBudgetWithoutPsram);
    MakeBundle(maker);
  }
  // One chapter at a time, each with its own importer, as a viewer that frees
  // the importer's memory between chapters would import them.
  for (const std::size_t chapter : {4U, 0U}) {
    BookImporter importer(card.storage, kBudgetWithoutPsram);
    ASSERT_TRUE(importer.OpenBook(kBook));
    StepThrough(importer);
    ASSERT_TRUE(importer.BeginAdding(kBundle));
    StepThrough(importer);
    ASSERT_EQ(importer.CurrentState(), State::kAdding);
    ImportChapter(importer, chapter);
  }
  EXPECT_EQ(card.storage.OpenCount(), 0);
  const Read read = ReadBundle(card.storage);
  ASSERT_TRUE(read.opened);
  EXPECT_EQ(Placeless(read.records[4]), Placeless(inOrder.records[4]));
  EXPECT_EQ(Placeless(read.records[0]), Placeless(inOrder.records[0]));
  EXPECT_EQ(read.records[1].state, ChapterState::kNotImported);
  EXPECT_EQ(read.records[2].state, ChapterState::kNotImported);
}

TEST(BookImporter, ImportsEachBookWithItsOwnStyleSheets) {
  const Read inOrder = InOrder();
  ASSERT_EQ(inOrder.records.size(), kChapters);

  // Another book first, whose style sheet has the same name but other rules.
  Card card;
  card.storage.Put("/books/another.epub",
                   Epub(BookOfEveryKind(4, "Another",
                                        "p { font-weight: bold; font-style: italic; margin-left: 2em }\n"
                                        ".first::first-letter { float: none }\n")));
  BookImporter importer(card.storage, kBudgetWithoutPsram);
  ASSERT_TRUE(importer.OpenBook("/books/another.epub"));
  StepThrough(importer);
  ASSERT_TRUE(importer.BeginBundle("/imported/another.bundle", 1, "a test"));
  StepThrough(importer);
  ASSERT_TRUE(importer.BeginAdding("/imported/another.bundle"));
  StepThrough(importer);
  ImportChapter(importer, 0);
  const BundleChapter another = importer.Record();

  // Then the book, with the same importer.
  MakeBundle(importer);
  ASSERT_TRUE(importer.BeginAdding(kBundle));
  StepThrough(importer);
  ImportChapter(importer, 0);
  importer.Close();
  ASSERT_NE(another.directoryChecksum, inOrder.records[0].directoryChecksum);
  const Read read = ReadBundle(card.storage);
  ASSERT_TRUE(read.opened);
  EXPECT_EQ(Placeless(read.records[0]), Placeless(inOrder.records[0]));
  EXPECT_EQ(read.segments[0], inOrder.segments[0]);
}

TEST(BookImporter, HasThePackageForgetTheBooksFilesOnceChaptersAreAdded) {
  Card card;
  BookImporter importer(card.storage, kBudgetWithoutPsram);
  MakeBundle(importer);
  const std::size_t made = card.storage.Contents(std::string(kBundle)).size();
  // Building the bundle leaves the package whole.
  EXPECT_EQ(importer.Package().Spine().size(), kChapters);
  EXPECT_GT(importer.Package().Pictures(), 0U);
  const std::string language(importer.Package().Language());
  ASSERT_TRUE(importer.BeginAdding(kBundle));
  StepThrough(importer);
  // From here on, the table of rules has the memory that the files were in.
  EXPECT_TRUE(importer.Package().Spine().empty());
  EXPECT_EQ(importer.Package().Language(), language);
  for (std::size_t chapter = 0; chapter < kChapters; ++chapter) {
    ImportChapter(importer, chapter);
  }
  // The bundle can be opened for adding again, and not built again: the
  // importer leaves the bundle that is there unchanged.
  importer.CloseBundle();
  const Bytes before = card.storage.Contents(std::string(kBundle));
  EXPECT_GT(before.size(), made);
  ASSERT_TRUE(importer.BeginAdding(kBundle));
  StepThrough(importer);
  ImportChapter(importer, 0);
  importer.CloseBundle();
  const Bytes after = card.storage.Contents(std::string(kBundle));
  EXPECT_FALSE(importer.BeginBundle(kBundle, 7, "a test"));
  EXPECT_EQ(importer.Failed(), Failure::kOutOfTurn);
  EXPECT_EQ(card.storage.Contents(std::string(kBundle)), after);
  // Once the book is opened again, the importer builds its bundle again.
  MakeBundle(importer);
  EXPECT_EQ(card.storage.Contents(std::string(kBundle)).size(), made);
  importer.Close();
  EXPECT_TRUE(importer.Package().Title().empty());
}

TEST(BookImporter, ImportsAChapterOfABookThatFillsThePackagesMemory) {
  // 1,000 chapters and 1,669 pictures fill all 50,704 bytes of the budget
  // and the chapter importer's working memory.
  Card card(BookOfManyFiles(1000, 1669));
  BookImporter importer(card.storage, kBudgetWithoutPsram);
  EXPECT_EQ(importer.PackageBytes(), kBudgetWithoutPsram.packageBytes + bn::epub::ChapterImporter::kWorkBytes);
  MakeBundle(importer);
  EXPECT_EQ(importer.Package().MemoryUsed(), importer.PackageBytes());
  ASSERT_TRUE(importer.BeginAdding(kBundle));
  StepThrough(importer);
  ImportChapter(importer, 7);
  // The link and the picture lead where the package had them.
  EXPECT_EQ(importer.Importer().LinksWritten(), 1U);
  EXPECT_EQ(importer.Importer().LinksOutside(), 0U);
  EXPECT_EQ(importer.Importer().PicturesWritten(), 1U);
  EXPECT_EQ(importer.Importer().PicturesUnknown(), 0U);
  // Opened again after a chapter used the memory, the book still has all of it,
  // and the chapter is the same.
  const BundleChapter first = importer.Record();
  MakeBundle(importer);
  ASSERT_TRUE(importer.BeginAdding(kBundle));
  StepThrough(importer);
  ImportChapter(importer, 7);
  EXPECT_EQ(importer.Record(), first);
}

TEST(BookImporter, KeepsPathsBeforeOptionalPictureSizesInTheWorkspace) {
  // The largest package in the preceding test needs at least 16,091 bytes of paths.
  // Open it again after a chapter has overwritten the package buffers.
  Card card(BookOfManyFiles(1000, 1669));
  bn::reader::ReaderWorkspace workspace;
  using Use = bn::reader::ReaderWorkspace::Use;
  ASSERT_TRUE(workspace.Reserve(bn::reader::WorkspaceSizesFor(480)));
  ASSERT_TRUE(workspace.SwitchTo(Use::kImport));
  const auto bytes = workspace.Paths().Available();
  auto importer = bn::reader::MakeIn<BookImporter>(&workspace.Primary(), card.storage, kBudgetWithoutPsram, &workspace);
  ASSERT_NE(importer, nullptr);
  ASSERT_TRUE(importer->HasMemory());
  for (int pass = 0; pass < 2; ++pass) {
    MakeBundle(*importer);
    ASSERT_TRUE(importer->BeginAdding(kBundle));
    StepThrough(*importer);
    ASSERT_EQ(importer->CurrentState(), State::kAdding);
    EXPECT_GE(bytes - workspace.Paths().Available(), 16091U);
    ImportChapter(*importer, 7);
    EXPECT_EQ(importer->Importer().LinksWritten(), 1U);
    EXPECT_EQ(importer->Importer().LinksOutside(), 0U);
    EXPECT_EQ(importer->Importer().PicturesWritten(), 1U);
    EXPECT_EQ(importer->Importer().PicturesUnknown(), 0U);
    importer->Close();
    EXPECT_EQ(workspace.Paths().Available(), bytes);
  }
  importer.reset();
  EXPECT_TRUE(workspace.SwitchTo(Use::kPages));
}

TEST(BookImporter, KeepsTheLargestTableOfPathsInTheWorkspace) {
  // One chapter and as many pictures as the package's memory holds.
  constexpr std::size_t kPackageBytes = kBudgetWithoutPsram.packageBytes + bn::epub::ChapterImporter::kWorkBytes;
  constexpr std::size_t kPictures = (kPackageBytes - bn::epub::Package::kBytesPerFile - sizeof(bn::epub::SpineItem)) /
                                    bn::epub::Package::kBytesPerFile;
  Card card(BookOfManyFiles(1, kPictures));
  bn::reader::ReaderWorkspace workspace;
  using Use = bn::reader::ReaderWorkspace::Use;
  ASSERT_TRUE(workspace.Reserve(bn::reader::WorkspaceSizesFor(480)));
  ASSERT_TRUE(workspace.SwitchTo(Use::kImport));
  const auto bytes = workspace.Paths().Available();
  const auto importer =
      bn::reader::MakeIn<BookImporter>(&workspace.Primary(), card.storage, kBudgetWithoutPsram, &workspace);
  ASSERT_TRUE(importer && importer->HasMemory());
  MakeBundle(*importer);
  ASSERT_TRUE(importer->BeginAdding(kBundle));
  StepThrough(*importer);
  ASSERT_EQ(importer->CurrentState(), State::kAdding);
  EXPECT_GE(bytes - workspace.Paths().Available(), bn::epub::BookPaths::MostBytesFor(kPackageBytes));
  ImportChapter(*importer, 0);
  EXPECT_EQ(importer->Importer().PicturesWritten(), 1U);
  EXPECT_EQ(importer->Importer().PicturesUnknown(), 0U);
}

TEST(BookImporter, ReportsThatATableOfPathsTooLargeForTheWorkspaceNeedsMoreMemory) {
  Card card(bn::test::BookOfTooManyPaths(1));
  bn::reader::ReaderWorkspace workspace;
  using Use = bn::reader::ReaderWorkspace::Use;
  ASSERT_TRUE(workspace.Reserve(bn::reader::WorkspaceSizesFor(480)));
  ASSERT_TRUE(workspace.SwitchTo(Use::kImport));
  ASSERT_LT(workspace.Paths().Available(), 27975U);
  const auto importer =
      bn::reader::MakeIn<BookImporter>(&workspace.Primary(), card.storage, kBudgetWithoutPsram, &workspace);
  ASSERT_TRUE(importer && importer->HasMemory());
  MakeBundle(*importer);
  ASSERT_TRUE(importer->BeginAdding(kBundle));
  StepThrough(*importer);
  EXPECT_EQ(importer->CurrentState(), State::kFailed);
  EXPECT_EQ(importer->Failed(), Failure::kNotAddedTo);
  EXPECT_STREQ(importer->FailedStatus(), "no memory to keep the book's paths");
  EXPECT_TRUE(importer->OutOfMemory());
}

TEST(BookImporter, ReportsThatABookOfTooManyFilesNeedsMoreMemory) {
  // With one picture less, this book would fill the memory exactly.
  Card card(BookOfManyFiles(1000, 1670));
  BookImporter importer(card.storage, kBudgetWithoutPsram);
  ASSERT_TRUE(importer.OpenBook(kBook));
  StepThrough(importer);
  EXPECT_EQ(importer.CurrentState(), State::kFailed);
  EXPECT_EQ(importer.Failed(), Failure::kPackage);
  EXPECT_TRUE(importer.OutOfMemory());
}

TEST(BookImporter, ImportsAChapterAgain) {
  const Read inOrder = InOrder();
  ASSERT_EQ(inOrder.records.size(), kChapters);
  Card card;
  BookImporter importer(card.storage, kBudgetWithoutPsram);
  MakeBundle(importer);
  ASSERT_TRUE(importer.BeginAdding(kBundle));
  StepThrough(importer);
  ImportChapter(importer, 0);
  ImportChapter(importer, 0);
  importer.Close();
  const Read read = ReadBundle(card.storage);
  ASSERT_TRUE(read.opened);
  EXPECT_EQ(Placeless(read.records[0]), Placeless(inOrder.records[0]));
  EXPECT_EQ(read.segments[0], inOrder.segments[0]);
}

TEST(BookImporter, LetsTheCallerAbandonAChapterBetweenAnyTwoSteps) {
  const Read inOrder = InOrder();
  ASSERT_EQ(inOrder.records.size(), kChapters);

  // How many steps chapter 4 takes, including its commit, after chapter 0 as
  // below. The steps a chapter takes depend on what was imported before it.
  std::size_t steps = 0;
  {
    Card card;
    BookImporter importer(card.storage, kBudgetWithoutPsram);
    MakeBundle(importer);
    ASSERT_TRUE(importer.BeginAdding(kBundle));
    StepThrough(importer);
    ImportChapter(importer, 0);
    ASSERT_TRUE(importer.BeginChapter(4));
    steps = StepThrough(importer);
  }
  ASSERT_GT(steps, 5U);

  for (std::size_t givenUpAfter = 0; givenUpAfter <= steps; ++givenUpAfter) {
    Card card;
    BookImporter importer(card.storage, kBudgetWithoutPsram);
    MakeBundle(importer);
    ASSERT_TRUE(importer.BeginAdding(kBundle));
    StepThrough(importer);
    ImportChapter(importer, 0);
    ASSERT_TRUE(importer.BeginChapter(4));
    for (std::size_t step = 0; step < givenUpAfter; ++step) {
      ASSERT_TRUE(importer.Step());
    }
    importer.Close();
    EXPECT_EQ(importer.CurrentState(), State::kNothing);
    EXPECT_EQ(card.storage.OpenCount(), 0);

    // The bundle opens, with the chapter before as it was, and the abandoned
    // chapter either committed or not.
    const Read given = ReadBundle(card.storage);
    ASSERT_TRUE(given.opened) << "abandoned after " << givenUpAfter << " steps";
    EXPECT_EQ(Placeless(given.records[0]), Placeless(inOrder.records[0]));
    EXPECT_TRUE(given.records[4].state == ChapterState::kNotImported ||
                Placeless(given.records[4]) == Placeless(inOrder.records[4]))
        << "abandoned after " << givenUpAfter << " steps";

    // The importer then imports it again as if nothing had happened.
    ASSERT_TRUE(importer.OpenBook(kBook));
    StepThrough(importer);
    ASSERT_TRUE(importer.BeginAdding(kBundle));
    StepThrough(importer);
    ImportChapter(importer, 4);
    importer.Close();
    const Read read = ReadBundle(card.storage);
    ASSERT_TRUE(read.opened);
    EXPECT_EQ(Placeless(read.records[4]), Placeless(inOrder.records[4]))
        << "abandoned after " << givenUpAfter << " steps";
    EXPECT_EQ(read.segments[4], inOrder.segments[4]) << "abandoned after " << givenUpAfter << " steps";
  }
}

// Chapter 0 of the book spread out, as the importer imports it from a card
// that fails no read.
Read SpreadOutRead(const std::vector<bn::test::BookFile>& book = BookSpreadOut()) {
  Card card(book);
  BookImporter importer(card.storage, kBudgetWithoutPsram);
  MakeBundle(importer);
  EXPECT_TRUE(importer.BeginAdding(kBundle));
  StepThrough(importer);
  ImportChapter(importer, 0);
  EXPECT_FALSE(importer.ChapterBegunAgain());
  importer.Close();
  return ReadBundle(card.storage);
}

// Imports chapter 0 of `book`, spread out, which has a style sheet and two
// pictures, once for each read of storage that the import makes. Each time,
// the card fails `count` reads in a row, beginning with that read. Calls
// `check` with the card, the importer and which read failed first, and returns
// how many imports had a failed read.
template <typename Check>
int FailEachReadOfAChapter(int count, const std::vector<bn::test::BookFile>& book, Check check) {
  int failed = 0;
  for (int after = 0; after < 1000; ++after) {
    Card card(book);
    BookImporter importer(card.storage, kBudgetWithoutPsram);
    MakeBundle(importer);
    EXPECT_TRUE(importer.BeginAdding(kBundle));
    StepThrough(importer);
    card.storage.failReadAfter = after;
    card.storage.failReadCount = count;
    if (importer.BeginChapter(0)) {
      StepThrough(importer);
    }
    card.storage.failReadAfter = -1;
    card.storage.failReadCount = 1;
    if (card.storage.readsFailed == 0) {
      break;  // The import makes no more reads than `after`.
    }
    ++failed;
    check(card, importer, after);
  }
  return failed;
}

// Imports chapter 0 of `book` once for each read that the import makes, with
// that read failing: the importer begins the chapter again, and the chapter is
// the one that no failed read made. Returns how often it began again.
int ImportsAgain(const std::vector<bn::test::BookFile>& book) {
  const Read whole = SpreadOutRead(book);
  EXPECT_EQ(whole.records.size(), kChapters);
  if (whole.records.size() != kChapters) {
    return 0;
  }
  EXPECT_EQ(whole.records[0].state, ChapterState::kWhole);
  int again = 0;
  const int failed = FailEachReadOfAChapter(1, book, [&](Card& card, BookImporter& importer, int after) {
    if (importer.CurrentState() == State::kFailed) {
      // The bundle's own code reports a read of the bundle that fails.
      EXPECT_NE(importer.Failed(), Failure::kCardNotRead) << "read " << after;
      importer.Close();
      const Read left = ReadBundle(card.storage);
      ASSERT_TRUE(left.opened) << "read " << after;
      EXPECT_EQ(left.records[0].state, ChapterState::kNotImported) << "read " << after;
      return;
    }
    ASSERT_EQ(importer.CurrentState(), State::kAdding) << "read " << after;
    EXPECT_TRUE(importer.ChapterBegunAgain()) << "read " << after;
    ++again;
    importer.Close();
    const Read read = ReadBundle(card.storage);
    ASSERT_TRUE(read.opened) << "read " << after;
    EXPECT_EQ(Placeless(read.records[0]), Placeless(whole.records[0])) << "read " << after;
    EXPECT_EQ(read.segments[0], whole.segments[0]) << "read " << after;
  });
  EXPECT_GE(failed, again);
  return again;
}

TEST(BookImporter, ImportsAChapterAgainWhenTheCardFailsOneRead) {
  // The reads of the document's head, of its sheet, of the document and of
  // its pictures.
  EXPECT_GE(ImportsAgain(BookSpreadOut()), 4);
}

// Rules that fill the table of rules without PSRAM several times over, and
// then some for the book's own elements.
std::string ManyRules() {
  std::string rules;
  for (int i = 0; i < 2500; ++i) {
    rules += ".unused-" + std::to_string(i) + " { margin-left: " + std::to_string(i % 40) + "px; width: 3em }\n";
  }
  return rules + "h1 { text-transform: uppercase }\np.first { text-align: right }\n.small { font-weight: bold }\n";
}

TEST(BookImporter, GivesEachChapterTheRulesThatItCanUseWhereTheTableHasNoRoomForAll) {
  // With PSRAM the table has room for more of them, and neither holds them all.
  const std::vector<bn::test::BookFile> book = BookOfEveryKind(40, "The Book", ManyRules());
  std::vector<Read> reads;
  for (const bn::epub::MemoryBudget& budget : {kBudgetWithoutPsram, bn::epub::kBudgetWithPsram}) {
    for (const bool backwards : {false, true}) {
      Card card(book);
      BookImporter importer(card.storage, budget);
      MakeBundle(importer);
      ASSERT_TRUE(importer.BeginAdding(kBundle));
      StepThrough(importer);
      for (std::size_t i = 0; i < kChapters; ++i) {
        const std::size_t chapter = backwards ? kChapters - 1 - i : i;
        ImportChapter(importer, chapter);
        EXPECT_EQ(importer.Importer().RulesLeftOut(), 0U);
        EXPECT_EQ(importer.HadDocument(), chapter != 1 && chapter != 3);
        EXPECT_TRUE(importer.Importer().ChoseRules() || !importer.HadDocument());
      }
      importer.Close();
      reads.push_back(ReadBundle(card.storage));
      ASSERT_TRUE(reads.back().opened);
    }
  }
  for (const Read& read : reads) {
    EXPECT_EQ(read.segments, reads.front().segments);
  }
  // And the last of the rules, which are the first to have no room, count: the
  // book without them has another first chapter.
  Card card(BookOfEveryKind(40));
  BookImporter importer(card.storage, kBudgetWithoutPsram);
  MakeBundle(importer);
  ASSERT_TRUE(importer.BeginAdding(kBundle));
  StepThrough(importer);
  ImportChapter(importer, 0);
  importer.Close();
  EXPECT_NE(ReadBundle(card.storage).segments[0], reads.front().segments[0]);
}

TEST(BookImporter, ImportsAChapterAgainWhenTheCardFailsAReadWhileItChoosesTheChaptersRules) {
  EXPECT_GE(ImportsAgain(bn::test::SpreadOut(BookOfEveryKind(40, "The Book", ManyRules()))), 8);
}

TEST(BookImporter, CommitsNothingForAChapterWhenTheCardFailsTwoReads) {
  const Read whole = SpreadOutRead();
  ASSERT_EQ(whole.records.size(), kChapters);
  int notRead = 0;
  FailEachReadOfAChapter(2, BookSpreadOut(), [&](Card& card, BookImporter& importer, int after) {
    ASSERT_EQ(importer.CurrentState(), State::kFailed) << "read " << after;
    // The bundle's own code reports a read of the bundle that fails.
    if (importer.Failed() == Failure::kCardNotRead) {
      ++notRead;
      EXPECT_STREQ(BookImporter::FailureName(importer.Failed()), "the card failed to read the book");
      EXPECT_STREQ(importer.FailedStatus(), "failed");
    }
    importer.Close();
    const Read left = ReadBundle(card.storage);
    ASSERT_TRUE(left.opened) << "read " << after;
    EXPECT_EQ(left.records[0].state, ChapterState::kNotImported) << "read " << after;

    // The chapter is imported later as if nothing had happened.
    ASSERT_TRUE(importer.OpenBook(kBook));
    StepThrough(importer);
    ASSERT_TRUE(importer.BeginAdding(kBundle));
    StepThrough(importer);
    ImportChapter(importer, 0);
    EXPECT_FALSE(importer.ChapterBegunAgain());
    importer.Close();
    const Read read = ReadBundle(card.storage);
    ASSERT_TRUE(read.opened) << "read " << after;
    EXPECT_EQ(Placeless(read.records[0]), Placeless(whole.records[0])) << "read " << after;
    EXPECT_EQ(read.segments[0], whole.segments[0]) << "read " << after;
  });
  EXPECT_GE(notRead, 4);
}

TEST(BookImporter, OpensABundleAsCodeThatOnlyReadsItWould) {
  Card card;
  BookImporter importer(card.storage, kBudgetWithoutPsram);
  MakeBundle(importer);
  ASSERT_TRUE(importer.BeginAdding(kBundle));
  StepThrough(importer);
  ImportChapter(importer, 4);
  importer.CloseBundle();
  EXPECT_EQ(importer.CurrentState(), State::kBookOpen);

  ASSERT_TRUE(importer.BeginReading(kBundle));
  StepThrough(importer);
  ASSERT_EQ(importer.CurrentState(), State::kReading);
  const std::expected<BundleChapter, BundleStatus> record = importer.Bundle().ReadChapter(4);
  ASSERT_TRUE(record.has_value());
  EXPECT_EQ(*record, importer.Record());
  EXPECT_EQ(importer.BundleFile().Size(), card.storage.Contents(std::string(kBundle)).size());
  EXPECT_EQ(importer.SparePage().size(), bn::epub::kBundlePageBytes);
  // The importer adds nothing to the bundle while it is open for reading.
  EXPECT_FALSE(importer.BeginChapter(0));
  EXPECT_EQ(importer.Failed(), Failure::kOutOfTurn);
}

TEST(BookImporter, ReportsWhatFailedAndWhy) {
  Card card;
  card.storage.Put("/books/none.epub", Bytes(400, 'x'));
  BookImporter importer(card.storage, kBudgetWithoutPsram);
  ASSERT_TRUE(importer.HasMemory());

  EXPECT_FALSE(importer.OpenBook("/books/gone.epub"));
  EXPECT_EQ(importer.CurrentState(), State::kFailed);
  EXPECT_EQ(importer.Failed(), Failure::kBookNotOpened);
  EXPECT_STREQ(BookImporter::FailureName(importer.Failed()), "the importer cannot open the EPUB");
  EXPECT_STREQ(importer.FailedStatus(), "not found");

  EXPECT_FALSE(importer.OpenBook("/books/none.epub"));
  EXPECT_EQ(importer.Failed(), Failure::kNotZip);
  EXPECT_STREQ(BookImporter::FailureName(importer.Failed()), "the importer cannot read the EPUB as a ZIP file");

  // The importer rejects a request made out of turn.
  importer.Close();
  EXPECT_FALSE(importer.BeginBundle(kBundle, 0, "a test"));
  EXPECT_EQ(importer.Failed(), Failure::kOutOfTurn);
  EXPECT_FALSE(importer.Step());

  // The importer does not add to a bundle that does not exist, and adds to one
  // once it is built.
  ASSERT_TRUE(importer.OpenBook(kBook));
  StepThrough(importer);
  EXPECT_EQ(importer.Failed(), Failure::kNone);
  EXPECT_FALSE(importer.BeginAdding(kBundle));
  EXPECT_EQ(importer.Failed(), Failure::kNotAddedTo);
  EXPECT_STREQ(importer.FailedStatus(), "not found");
  importer.Close();
  MakeBundle(importer);
  ASSERT_TRUE(importer.BeginAdding(kBundle));
  StepThrough(importer);
  EXPECT_EQ(importer.CurrentState(), State::kAdding);

  // A chapter that the book does not have.
  EXPECT_FALSE(importer.BeginChapter(kChapters));
  EXPECT_EQ(importer.Failed(), Failure::kSpine);

  // A bundle whose file cannot be created.
  importer.Close();
  ASSERT_TRUE(importer.OpenBook(kBook));
  StepThrough(importer);
  EXPECT_FALSE(importer.BeginBundle("/no-folder/a.bundle", 0, "a test"));
  EXPECT_EQ(importer.Failed(), Failure::kBundleNotCreated);
  EXPECT_FALSE(card.storage.Has("/no-folder/a.bundle"));
}

TEST(BookImporter, ReportsAFullCardApartFromOtherFailures) {
  Card card;
  BookImporter importer(card.storage, kBudgetWithoutPsram);
  ASSERT_TRUE(importer.HasMemory());

  // The card has no room to create the bundle.
  ASSERT_TRUE(importer.OpenBook(kBook));
  StepThrough(importer);
  card.storage.failCreates = StorageStatus::kNoSpace;
  EXPECT_FALSE(importer.BeginBundle(kBundle, 0, "a test"));
  EXPECT_EQ(importer.Failed(), Failure::kBundleNotCreated);
  EXPECT_TRUE(importer.CardFull());

  // Opening the book again clears it, and creating the bundle fails for
  // another reason.
  importer.Close();
  ASSERT_TRUE(importer.OpenBook(kBook));
  EXPECT_FALSE(importer.CardFull());
  StepThrough(importer);
  card.storage.failCreates = StorageStatus::kFailed;
  EXPECT_FALSE(importer.BeginBundle(kBundle, 0, "a test"));
  EXPECT_EQ(importer.Failed(), Failure::kBundleNotCreated);
  EXPECT_FALSE(importer.CardFull());
  card.storage.failCreates = StorageStatus::kOk;

  // The card has no room for the bundle's first write, which the importer
  // makes as it begins the bundle.
  importer.Close();
  ASSERT_TRUE(importer.OpenBook(kBook));
  StepThrough(importer);
  card.storage.failWrites = StorageStatus::kNoSpace;
  EXPECT_FALSE(importer.BeginBundle(kBundle, 0, "a test"));
  EXPECT_EQ(importer.Failed(), Failure::kBundleNotMade);
  EXPECT_STREQ(importer.FailedStatus(), "store failed");
  EXPECT_TRUE(importer.CardFull());

  // The same write fails for another reason.
  importer.Close();
  ASSERT_TRUE(importer.OpenBook(kBook));
  StepThrough(importer);
  card.storage.failWrites = StorageStatus::kFailed;
  EXPECT_FALSE(importer.BeginBundle(kBundle, 0, "a test"));
  EXPECT_EQ(importer.Failed(), Failure::kBundleNotMade);
  EXPECT_STREQ(importer.FailedStatus(), "store failed");
  EXPECT_FALSE(importer.CardFull());
}

TEST(BookImporter, ReportsThatABooksPackageNeedsMoreMemoryThanItHasApartFromOtherFailures) {
  Card card(BookOfManyFiles(10, 1700));
  card.storage.Put("/books/none.epub", Epub({{.name = "a.txt", .contents = "xx"}}));
  // The package reader shares one piece with the table of rules, as large as
  // the larger of their budgets, and borrows the chapter importer's. The
  // book's package needs more than the two.
  BookImporter importer(card.storage, bn::epub::MemoryBudget{.packageBytes = 64, .xmlBytes = 24576, .rulesBytes = 64});
  ASSERT_TRUE(importer.HasMemory());
  if (importer.OpenBook(kBook)) {
    StepThrough(importer);
  }
  EXPECT_EQ(importer.CurrentState(), State::kFailed);
  EXPECT_EQ(importer.Failed(), Failure::kPackage);
  EXPECT_STREQ(importer.FailedStatus(), "no memory");
  EXPECT_TRUE(importer.OutOfMemory());

  // A failure of another kind after it is not for memory: here, a call out
  // of turn.
  EXPECT_FALSE(importer.BeginChapter(0));
  EXPECT_EQ(importer.Failed(), Failure::kOutOfTurn);
  EXPECT_FALSE(importer.OutOfMemory());

  // The same book fails for memory again. Opening another book clears that
  // as it begins, and that book's package then fails for another reason: the
  // book has none.
  if (importer.OpenBook(kBook)) {
    StepThrough(importer);
  }
  ASSERT_TRUE(importer.OutOfMemory());
  ASSERT_TRUE(importer.OpenBook("/books/none.epub"));
  EXPECT_FALSE(importer.OutOfMemory());
  StepThrough(importer);
  EXPECT_EQ(importer.Failed(), Failure::kPackage);
  EXPECT_STREQ(importer.FailedStatus(), "no container");
  EXPECT_FALSE(importer.OutOfMemory());

  // With the budget of a device, the same book opens.
  BookImporter enough(card.storage, kBudgetWithoutPsram);
  ASSERT_TRUE(enough.OpenBook(kBook));
  StepThrough(enough);
  EXPECT_EQ(enough.CurrentState(), State::kBookOpen);
  EXPECT_FALSE(enough.OutOfMemory());
}

TEST(BookImporter, OpensAnEpubToAddToABundleOnlyIfTheBundleWasBuiltFromIt) {
  Card card;
  BookImporter importer(card.storage, kBudgetWithoutPsram);
  MakeBundle(importer);
  const bn::epub::BundleBook of = importer.Bundler().Book();
  importer.Close();

  // Another book, of another length: the importer rejects it at once.
  card.storage.Put("/books/shorter.epub", Epub(BookOfEveryKind(3)));
  EXPECT_FALSE(importer.OpenBookOf("/books/shorter.epub", of));
  EXPECT_EQ(importer.Failed(), Failure::kNotTheBook);
  EXPECT_STREQ(BookImporter::FailureName(importer.Failed()), "the EPUB is not the one its bundle was made from");
  EXPECT_STREQ(importer.FailedStatus(), "its length is not the one its bundle records");

  // The same files in another order: the same length, and the importer rejects
  // the EPUB once it has computed the checksum of its directory.
  std::vector<bn::test::BookFile> files = BookOfEveryKind(40);
  std::swap(files[4], files[5]);
  card.storage.Put("/books/reordered.epub", Epub(files));
  ASSERT_EQ(card.storage.Contents("/books/reordered.epub").size(), of.epubBytes);
  ASSERT_TRUE(importer.OpenBookOf("/books/reordered.epub", of));
  EXPECT_EQ(importer.CurrentState(), State::kSumming);
  StepThrough(importer);
  EXPECT_EQ(importer.CurrentState(), State::kFailed);
  EXPECT_EQ(importer.Failed(), Failure::kNotTheBook);
  EXPECT_STREQ(importer.FailedStatus(), "its directory's checksum is not the one its bundle records");

  // The book itself: the importer opens it and adds to its bundle.
  ASSERT_TRUE(importer.OpenBookOf(kBook, of));
  StepThrough(importer);
  ASSERT_EQ(importer.CurrentState(), State::kBookOpen);
  EXPECT_EQ(importer.Failed(), Failure::kNone);
  ASSERT_TRUE(importer.BeginAdding(kBundle));
  StepThrough(importer);
  ImportChapter(importer, 4);
  EXPECT_EQ(importer.Record().blocks, 40U);
}

TEST(BookImporter, OpensAnEpubByItsLengthAloneWhereItsCallerHasCheckedItsDirectory) {
  // The book spread out, so that the importer reads the card for the
  // directory apart from the files.
  Card card(BookSpreadOut());
  BookImporter importer(card.storage, kBudgetWithoutPsram);
  MakeBundle(importer);
  const bn::epub::BundleBook of = importer.Bundler().Book();
  importer.Close();

  // Another book, of another length: the importer still rejects it at once.
  card.storage.Put("/books/shorter.epub", Epub(BookOfEveryKind(3)));
  EXPECT_FALSE(importer.OpenBookOf("/books/shorter.epub", of, BookImporter::Check::kLengthOnly));
  EXPECT_EQ(importer.Failed(), Failure::kNotTheBook);
  EXPECT_STREQ(importer.FailedStatus(), "its length is not the one its bundle records");

  // The book itself, with the checksum of its directory computed, and then
  // without: the importer has it open at once, and reads the card less often.
  std::size_t before = card.storage.reads.size();
  ASSERT_TRUE(importer.OpenBookOf(kBook, of));
  EXPECT_EQ(importer.CurrentState(), State::kSumming);
  StepThrough(importer);
  ASSERT_EQ(importer.CurrentState(), State::kBookOpen);
  const std::size_t summed = card.storage.reads.size() - before;
  importer.Close();
  before = card.storage.reads.size();
  ASSERT_TRUE(importer.OpenBookOf(kBook, of, BookImporter::Check::kLengthOnly));
  ASSERT_EQ(importer.CurrentState(), State::kBookOpen);
  EXPECT_EQ(importer.Failed(), Failure::kNone);
  EXPECT_LT(card.storage.reads.size() - before, summed);
  ASSERT_TRUE(importer.BeginAdding(kBundle));
  StepThrough(importer);
  ImportChapter(importer, 4);
  EXPECT_EQ(importer.Record().blocks, 40U);
}

TEST(BookImporter, ReadsThePackageOnlyToMakeABundle) {
  // The book spread out, so that the importer reads the card for each of its
  // files apart.
  Card card(BookSpreadOut());
  BookImporter importer(card.storage, kBudgetWithoutPsram);
  const auto readsOfBook = [&card] {
    return std::ranges::count_if(card.storage.reads, [](const auto& read) { return read.path == kBook; });
  };
  auto before = readsOfBook();
  ASSERT_TRUE(importer.OpenBook(kBook));
  StepThrough(importer);
  const auto withPackage = readsOfBook() - before;
  MakeBundle(importer);
  const bn::epub::BundleBook of = importer.Bundler().Book();
  importer.Close();

  before = readsOfBook();
  ASSERT_TRUE(importer.OpenBookOf(kBook, of, BookImporter::Check::kLengthOnly));
  ASSERT_TRUE(importer.BeginAdding(kBundle));
  StepThrough(importer);
  ASSERT_EQ(importer.CurrentState(), State::kAdding);
  EXPECT_LE(readsOfBook() - before, 2) << "the end of its ZIP file, which says where the directory is";
  EXPECT_GT(withPackage, 3);
  EXPECT_TRUE(importer.Package().Spine().empty());

  // A bundle cannot be made without the package.
  importer.CloseBundle();
  ASSERT_EQ(importer.CurrentState(), State::kBookOpen);
  EXPECT_FALSE(importer.BeginBundle("/imported/another.bundle", 7, "a test"));
  EXPECT_EQ(importer.Failed(), Failure::kOutOfTurn);
  EXPECT_FALSE(card.storage.Has("/imported/another.bundle"));
}

// Whether the card failed a read of the EPUB, where it fails the read after
// the first `after` of those made since there were `from` of them.
bool OfTheEpub(const FakeStorage& storage, std::size_t from, int after) {
  return storage.reads.at(from + static_cast<std::size_t>(after)).path == kBook;
}

TEST(BookImporter, ReportsTheCardWhereItFailsAReadOfTheEpubAsTheImporterOpensTheBookAndMakesItsBundle) {
  int opening = 0;
  int making = 0;
  for (int after = 0; after < 1000; ++after) {
    Card card(BookSpreadOut());
    BookImporter importer(card.storage, kBudgetWithoutPsram);
    const std::size_t from = card.storage.reads.size();
    card.storage.failReadAfter = after;
    if (importer.OpenBook(kBook)) {
      StepThrough(importer);
    }
    const bool opened = importer.CurrentState() == State::kBookOpen;
    if (opened && importer.BeginBundle(kBundle, 7, "a test")) {
      StepThrough(importer);
    }
    card.storage.failReadAfter = -1;
    if (card.storage.readsFailed == 0) {
      break;  // The importer makes no more reads than `after`.
    }
    if (importer.CurrentState() != State::kFailed || !OfTheEpub(card.storage, from, after)) {
      continue;
    }
    ++(opened ? making : opening);
    EXPECT_EQ(importer.Failed(), Failure::kCardNotRead)
        << "read " << after << ": " << BookImporter::FailureName(importer.Failed());
    EXPECT_STREQ(importer.FailedStatus(), "failed") << "read " << after;
    // The importer then opens the book as if nothing had happened.
    MakeBundle(importer);
  }
  EXPECT_GE(opening, 2);
  EXPECT_GE(making, 1);
}

TEST(BookImporter, ReportsTheCardWhereThereIsNoneAndTheBookWhereTheCardDoesNotHaveIt) {
  Card card;
  BookImporter importer(card.storage, kBudgetWithoutPsram);
  EXPECT_FALSE(importer.OpenBook("/books/another.epub"));
  EXPECT_EQ(importer.Failed(), Failure::kBookNotOpened);
  EXPECT_STREQ(importer.FailedStatus(), "not found");
  card.storage.TakeOut();
  EXPECT_FALSE(importer.OpenBook(kBook));
  EXPECT_EQ(importer.Failed(), Failure::kCardNotRead);
}

// The bundle of the card's book, opened as a caller opens it to have the
// importer add chapters to it: for update.
struct CallersBundle {
  explicit CallersBundle(FakeStorage& storage, std::string_view path = kBundle)
      : opened(file.Open(storage, path, OpenMode::kUpdate) == StorageStatus::kOk &&
               bundle.Open(file) == BundleStatus::kOk) {}
  alignas(4) std::array<std::uint8_t, 4096> fileBuffer{};
  alignas(4) std::array<std::uint8_t, 4096> page{};
  BlockFile file{fileBuffer};
  Bundle bundle{page};
  bool opened;  // The file and the bundle, after the members above.
};

// A bundle of a book of one chapter and 1,500 pictures, whose table of paths,
// 9,007 bytes, runs over three pages of the file or more.
void MakeBundleOfManyPaths(Card& card) {
  BookImporter maker(card.storage, kBudgetWithoutPsram);
  MakeBundle(maker);
}

TEST(BookImporter, ReadsTheBooksPathsAPageAtATimeAndLetsTheCallerAbandonThem) {
  Card card(BookOfManyFiles(1, 1500));
  MakeBundleOfManyPaths(card);
  CallersBundle callers(card.storage);
  ASSERT_TRUE(callers.opened);
  BookImporter importer(card.storage, kBudgetWithoutPsram);
  const auto begin = [&] {
    return importer.BeginAddingTo(callers.bundle, callers.file, kBundle) &&
           importer.CurrentState() == State::kReadingPaths;
  };
  ASSERT_TRUE(importer.OpenBookOf(kBook, callers.bundle.Book(), BookImporter::Check::kLengthOnly));
  ASSERT_TRUE(begin());
  std::size_t steps = 0;
  for (bool more = true; more; ++steps) {
    const std::size_t reads = card.storage.reads.size();
    more = importer.Step();
    EXPECT_LE(card.storage.reads.size(), reads + 1);
  }
  ASSERT_EQ(importer.CurrentState(), State::kAdding);
  EXPECT_GE(steps, 3U);
  ImportChapter(importer, 0);
  const BundleChapter whole = importer.Record();
  EXPECT_EQ(importer.Importer().PicturesUnknown(), 0U);

  // Abandoned after each step, with the book kept open and with it closed: the
  // bundle stays open, and the importer reads the whole table the next time.
  for (std::size_t givenUpAfter = 0; givenUpAfter + 1 < steps; ++givenUpAfter) {
    for (const bool close : {false, true}) {
      importer.Close();
      ASSERT_TRUE(importer.OpenBookOf(kBook, callers.bundle.Book(), BookImporter::Check::kLengthOnly));
      ASSERT_TRUE(begin());
      for (std::size_t step = 0; step < givenUpAfter; ++step) {
        ASSERT_TRUE(importer.Step());
      }
      if (close) {
        importer.Close();
        ASSERT_TRUE(importer.OpenBookOf(kBook, callers.bundle.Book(), BookImporter::Check::kLengthOnly));
      } else {
        importer.CloseBundle();
      }
      ASSERT_TRUE(callers.bundle.IsOpen());
      ASSERT_TRUE(begin()) << givenUpAfter;
      EXPECT_EQ(StepThrough(importer) + 1, steps) << givenUpAfter;
      ASSERT_EQ(importer.CurrentState(), State::kAdding);
      ImportChapter(importer, 0);
      EXPECT_EQ(Placeless(importer.Record()), Placeless(whole)) << givenUpAfter;
    }
  }

  // With the book still open, the importer has the paths, and reads them no more.
  importer.CloseBundle();
  ASSERT_TRUE(importer.BeginAddingTo(callers.bundle, callers.file, kBundle));
  EXPECT_EQ(importer.CurrentState(), State::kAdding);
  ImportChapter(importer, 0);
  EXPECT_EQ(Placeless(importer.Record()), Placeless(whole));
}

TEST(BookImporter, TakesTheBooksLanguageFromTheBundle) {
  // A document that names no language of its own, in a French book: its
  // quotation gets the marks of the book's language.
  std::vector<bn::test::BookFile> files = bn::test::BookOfChapters(1, 1);
  const auto replace = [&files](std::string_view from, std::string_view to) {
    int replaced = 0;
    for (bn::test::BookFile& file : files) {
      if (const std::size_t at = file.contents.find(from); at != std::string::npos) {
        file.contents.replace(at, from.size(), to);
        ++replaced;
      }
    }
    return replaced;
  };
  ASSERT_EQ(replace("<dc:language>en</dc:language>", "<dc:language>fr</dc:language>"), 1);
  ASSERT_EQ(replace("</body>", "<p><q>oui</q></p></body>"), 1);
  Card card(files);
  {
    BookImporter maker(card.storage, kBudgetWithoutPsram);
    MakeBundle(maker);
  }
  CallersBundle callers(card.storage);
  ASSERT_TRUE(callers.opened);
  BookImporter importer(card.storage, kBudgetWithoutPsram);
  ASSERT_TRUE(importer.OpenBookOf(kBook, callers.bundle.Book(), BookImporter::Check::kLengthOnly));
  ASSERT_TRUE(importer.BeginAddingTo(callers.bundle, callers.file, kBundle));
  StepThrough(importer);
  ImportChapter(importer, 0);
  const std::vector<std::uint8_t> bytes = card.storage.Contents(std::string(kBundle));
  EXPECT_NE(std::string(bytes.begin(), bytes.end()).find("\xC2\xABoui\xC2\xBB"), std::string::npos);
}

TEST(BookImporter, AddsNothingToABundleWhosePathsItCannotRead) {
  Card card(BookOfManyFiles(1, 1500));
  MakeBundleOfManyPaths(card);
  const auto expectFails = [&card](Failure failure, std::string_view status) {
    CallersBundle callers(card.storage);
    ASSERT_TRUE(callers.opened);
    BookImporter importer(card.storage, kBudgetWithoutPsram);
    ASSERT_TRUE(importer.OpenBookOf(kBook, callers.bundle.Book(), BookImporter::Check::kLengthOnly));
    ASSERT_TRUE(importer.BeginAddingTo(callers.bundle, callers.file, kBundle));
    if (failure == Failure::kCardNotRead) {
      card.storage.failReadAfter = 1;
    }
    StepThrough(importer);
    card.storage.failReadAfter = -1;
    EXPECT_EQ(importer.CurrentState(), State::kFailed);
    EXPECT_EQ(importer.Failed(), failure);
    EXPECT_EQ(std::string_view(importer.FailedStatus()), status);
    EXPECT_FALSE(importer.OutOfMemory());
    EXPECT_FALSE(importer.BeginChapter(0));
    EXPECT_TRUE(callers.bundle.IsOpen());
    ASSERT_EQ(callers.file.Reopen(card.storage, kBundle), StorageStatus::kOk);
    const std::expected<BundleChapter, BundleStatus> record = callers.bundle.ReadChapter(0);
    ASSERT_TRUE(record.has_value());
    EXPECT_EQ(record->state, ChapterState::kNotImported);
  };
  expectFails(Failure::kCardNotRead, "failed");
  // One bit of the last hash. A path that led to another chapter or picture
  // would stay in the bundle.
  ASSERT_TRUE(bn::test::FlipTableBit(card.storage, kBundle, bn::epub::BundleTable::kPaths, 9000));
  expectFails(Failure::kNotAddedTo, "damaged");
}

TEST(BookImporter, AddsChaptersToABundleThatItsCallerHasOpen) {
  const Read inOrder = InOrder();
  ASSERT_EQ(inOrder.records.size(), kChapters);
  Card card;
  {
    BookImporter maker(card.storage, kBudgetWithoutPsram);
    MakeBundle(maker);
  }
  {
    CallersBundle callers(card.storage);
    ASSERT_TRUE(callers.opened);
    BookImporter importer(card.storage, kBudgetWithoutPsram);
    // Only once a book is open, and only to a bundle that is open.
    EXPECT_FALSE(importer.BeginAddingTo(callers.bundle, callers.file, kBundle));
    EXPECT_EQ(importer.Failed(), Failure::kOutOfTurn);
    ASSERT_TRUE(importer.OpenBookOf(kBook, callers.bundle.Book()));
    StepThrough(importer);
    ASSERT_EQ(importer.CurrentState(), State::kBookOpen);
    alignas(4) std::array<std::uint8_t, 4096> closedBuffer{};
    alignas(4) std::array<std::uint8_t, 4096> closedPage{};
    BlockFile closedFile{closedBuffer};
    Bundle closed{closedPage};
    EXPECT_FALSE(importer.BeginAddingTo(closed, closedFile, kBundle));
    EXPECT_EQ(importer.Failed(), Failure::kOutOfTurn);
    ASSERT_TRUE(importer.OpenBookOf(kBook, callers.bundle.Book()));
    StepThrough(importer);
    ASSERT_EQ(importer.CurrentState(), State::kBookOpen);

    // The importer reads none of the bundle but the book's language and paths,
    // which are in one page of it.
    const std::size_t before = card.storage.reads.size();
    ASSERT_TRUE(importer.BeginAddingTo(callers.bundle, callers.file, kBundle));
    EXPECT_EQ(importer.CurrentState(), State::kReadingPaths);
    EXPECT_FALSE(importer.Step());
    EXPECT_EQ(importer.CurrentState(), State::kAdding);
    EXPECT_LE(card.storage.reads.size(), before + 1);
    EXPECT_EQ(&importer.Bundle(), &callers.bundle);
    const std::uint32_t notImported = callers.bundle.Totals().notImported;
    for (const std::size_t chapter : {4U, 0U}) {
      ImportChapter(importer, chapter);
      // The caller's bundle is up to date after each commit.
      const std::expected<BundleChapter, BundleStatus> record = callers.bundle.ReadChapter(chapter);
      ASSERT_TRUE(record.has_value());
      EXPECT_EQ(Placeless(*record), Placeless(inOrder.records[chapter])) << "chapter " << chapter;
    }
    EXPECT_EQ(callers.bundle.Totals().notImported, notImported - 2);

    // Closing leaves the caller's bundle open, and the caller's file.
    importer.Close();
    EXPECT_EQ(importer.CurrentState(), State::kNothing);
    EXPECT_TRUE(callers.bundle.IsOpen());
    EXPECT_TRUE(callers.file.IsOpen());
    EXPECT_EQ(card.storage.OpenCount(), 1);
  }
  const Read read = ReadBundle(card.storage);
  ASSERT_TRUE(read.opened);
  for (const std::size_t chapter : {4U, 0U}) {
    EXPECT_EQ(Placeless(read.records[chapter]), Placeless(inOrder.records[chapter])) << "chapter " << chapter;
    EXPECT_EQ(read.segments[chapter], inOrder.segments[chapter]) << "chapter " << chapter;
  }
  EXPECT_EQ(read.records[1].state, ChapterState::kNotImported);
}

TEST(BookImporter, ImportsEachBookWithItsOwnStyleSheetsIntoItsOwnBundleOrItsCallers) {
  const Read inOrder = InOrder();
  ASSERT_EQ(inOrder.records.size(), kChapters);

  // Another book, whose style sheet has the same name but other rules, and
  // what the importer makes of its first chapter.
  constexpr std::string_view kAnother = "/books/another.epub";
  constexpr std::string_view kAnotherBundle = "/imported/another.bundle";
  Card card;
  card.storage.Put(std::string(kAnother),
                   Epub(BookOfEveryKind(4, "Another",
                                        "p { font-weight: bold; font-style: italic; margin-left: 2em }\n"
                                        ".first::first-letter { float: none }\n")));
  BookImporter importer(card.storage, kBudgetWithoutPsram);
  ASSERT_TRUE(importer.OpenBook(kAnother));
  StepThrough(importer);
  ASSERT_TRUE(importer.BeginBundle(kAnotherBundle, 1, "a test"));
  StepThrough(importer);
  ASSERT_TRUE(importer.BeginAdding(kAnotherBundle));
  StepThrough(importer);
  ImportChapter(importer, 0);
  const BundleChapter another = importer.Record();

  // The book next, with the same importer.
  MakeBundle(importer);
  ASSERT_TRUE(importer.BeginAdding(kBundle));
  StepThrough(importer);
  ImportChapter(importer, 0);
  ASSERT_NE(importer.Record().directoryChecksum, another.directoryChecksum);
  importer.Close();

  // Then the other book again, added to its bundle as the test has it open:
  // the importer reads that book's style sheet again, not the rules of the
  // book before.
  {
    CallersBundle callers(card.storage, kAnotherBundle);
    ASSERT_TRUE(callers.opened);
    ASSERT_TRUE(importer.OpenBookOf(kAnother, callers.bundle.Book(), BookImporter::Check::kLengthOnly));
    StepThrough(importer);
    ASSERT_TRUE(importer.BeginAddingTo(callers.bundle, callers.file, kAnotherBundle));
    StepThrough(importer);
    ImportChapter(importer, 0);
    EXPECT_EQ(Placeless(importer.Record()), Placeless(another));
    importer.Close();
  }

  // And the book once more, which the importer adds to a bundle of its own
  // again, now that the test's bundle is gone.
  ASSERT_TRUE(importer.OpenBook(kBook));
  StepThrough(importer);
  ASSERT_TRUE(importer.BeginAdding(kBundle));
  StepThrough(importer);
  ImportChapter(importer, 1);
  importer.Close();
  const Read read = ReadBundle(card.storage);
  ASSERT_TRUE(read.opened);
  for (const std::size_t chapter : {0U, 1U}) {
    EXPECT_EQ(Placeless(read.records[chapter]), Placeless(inOrder.records[chapter])) << "chapter " << chapter;
    EXPECT_EQ(read.segments[chapter], inOrder.segments[chapter]) << "chapter " << chapter;
  }
}

TEST(BookImporter, LeavesItsCallersBundleToBeOpenedAgainAfterAChapterAbandonedBetweenAnyTwoSteps) {
  const Read inOrder = InOrder();
  ASSERT_EQ(inOrder.records.size(), kChapters);

  // Imports chapter 0 into the caller's bundle, begins chapter 4, and runs
  // `steps` of it, or all of them; returns how many it ran.
  const auto abandon = [](FakeStorage& storage, std::size_t steps) {
    CallersBundle callers(storage);
    EXPECT_TRUE(callers.opened);
    BookImporter importer(storage, kBudgetWithoutPsram);
    EXPECT_TRUE(importer.OpenBookOf(kBook, callers.bundle.Book(), BookImporter::Check::kLengthOnly));
    StepThrough(importer);
    EXPECT_TRUE(importer.BeginAddingTo(callers.bundle, callers.file, kBundle));
    StepThrough(importer);
    ImportChapter(importer, 0);
    EXPECT_TRUE(importer.BeginChapter(4));
    std::size_t ran = 0;
    while (ran < steps && importer.Step()) {
      ++ran;
    }
    return ran;
  };
  std::size_t steps = 0;
  {
    Card card;
    BookImporter maker(card.storage, kBudgetWithoutPsram);
    MakeBundle(maker);
    maker.Close();
    steps = abandon(card.storage, 1'000'000U);
  }
  ASSERT_GT(steps, 5U);

  for (std::size_t givenUpAfter = 0; givenUpAfter <= steps; ++givenUpAfter) {
    Card card;
    {
      BookImporter maker(card.storage, kBudgetWithoutPsram);
      MakeBundle(maker);
    }
    abandon(card.storage, givenUpAfter);
    EXPECT_EQ(card.storage.OpenCount(), 0);

    // The caller opens the bundle again: the chapter before as it was, and the
    // abandoned chapter either committed or not.
    const Read given = ReadBundle(card.storage);
    ASSERT_TRUE(given.opened) << "abandoned after " << givenUpAfter << " steps";
    EXPECT_EQ(Placeless(given.records[0]), Placeless(inOrder.records[0]));
    EXPECT_TRUE(given.records[4].state == ChapterState::kNotImported ||
                Placeless(given.records[4]) == Placeless(inOrder.records[4]))
        << "abandoned after " << givenUpAfter << " steps";

    // The importer then imports it into the bundle opened again as if nothing
    // had happened.
    {
      CallersBundle again(card.storage);
      ASSERT_TRUE(again.opened);
      BookImporter importer(card.storage, kBudgetWithoutPsram);
      ASSERT_TRUE(importer.OpenBookOf(kBook, again.bundle.Book(), BookImporter::Check::kLengthOnly));
      StepThrough(importer);
      ASSERT_TRUE(importer.BeginAddingTo(again.bundle, again.file, kBundle));
      StepThrough(importer);
      ImportChapter(importer, 4);
    }
    const Read read = ReadBundle(card.storage);
    ASSERT_TRUE(read.opened);
    EXPECT_EQ(Placeless(read.records[4]), Placeless(inOrder.records[4]))
        << "abandoned after " << givenUpAfter << " steps";
    EXPECT_EQ(read.segments[4], inOrder.segments[4]) << "abandoned after " << givenUpAfter << " steps";
  }
}

TEST(BookImporter, ImportsTheNextChapterThroughItsCallersFileAfterTheCardFailedAChapter) {
  const Read inOrder = InOrder();
  ASSERT_EQ(inOrder.records.size(), kChapters);
  Card card;
  {
    BookImporter maker(card.storage, kBudgetWithoutPsram);
    MakeBundle(maker);
  }
  CallersBundle callers(card.storage);
  ASSERT_TRUE(callers.opened);
  BookImporter importer(card.storage, kBudgetWithoutPsram);
  ASSERT_TRUE(importer.OpenBookOf(kBook, callers.bundle.Book(), BookImporter::Check::kLengthOnly));
  StepThrough(importer);
  ASSERT_TRUE(importer.BeginAddingTo(callers.bundle, callers.file, kBundle));
  StepThrough(importer);
  ImportChapter(importer, 0);
  // The card fails a read that the caller makes through the file it lent,
  // between two chapters.
  std::array<std::uint8_t, 4> few{};
  card.storage.failReadAfter = 0;
  EXPECT_FALSE(callers.file.ReadAt(8192, few));
  ASSERT_EQ(card.storage.readsFailed, 1);
  ImportChapter(importer, 1);
  EXPECT_FALSE(importer.ChapterBegunAgain());
  // And one while the importer imports the next: the importer begins that
  // chapter again.
  ASSERT_TRUE(importer.BeginChapter(4));
  ASSERT_TRUE(importer.Step());
  ASSERT_EQ(importer.CurrentState(), State::kImporting);
  card.storage.failReadAfter = 0;
  EXPECT_FALSE(callers.file.ReadAt(0, few));
  ASSERT_EQ(card.storage.readsFailed, 2);
  StepThrough(importer);
  ASSERT_EQ(importer.CurrentState(), State::kAdding) << BookImporter::FailureName(importer.Failed());
  EXPECT_TRUE(importer.ChapterBegunAgain());
  importer.Close();
  callers.bundle.Close();
  callers.file.Close();
  const Read read = ReadBundle(card.storage);
  ASSERT_TRUE(read.opened);
  for (const std::size_t chapter : {0U, 1U, 4U}) {
    EXPECT_EQ(Placeless(read.records[chapter]), Placeless(inOrder.records[chapter])) << "chapter " << chapter;
    EXPECT_EQ(read.segments[chapter], inOrder.segments[chapter]) << "chapter " << chapter;
  }
}

TEST(BookImporter, ImportsTheNextChapterAfterTheCardRejectedAWriteToAnotherFile) {
  const Read inOrder = InOrder();
  ASSERT_EQ(inOrder.records.size(), kChapters);
  Card card;
  BookImporter importer(card.storage, kBudgetWithoutPsram);
  MakeBundle(importer);
  ASSERT_TRUE(importer.BeginAdding(kBundle));
  StepThrough(importer);
  ImportChapter(importer, 0);
  // Between two chapters, everything written to the bundle is synced.
  card.storage.Put("/other", {});
  const bn::core::FileHandle other = card.storage.Open("/other", OpenMode::kUpdate).value_or(bn::core::kNoFile);
  ASSERT_NE(other, bn::core::kNoFile);
  card.storage.failWriteAfter = 0;
  EXPECT_EQ(card.storage.WriteAt(other, 0, std::array<std::uint8_t, 4>{}), StorageStatus::kFailed);
  card.storage.Close(other);
  ImportChapter(importer, 1);
  EXPECT_FALSE(importer.ChapterBegunAgain());
  importer.Close();
  const Read read = ReadBundle(card.storage);
  ASSERT_TRUE(read.opened);
  EXPECT_EQ(read.records[1], inOrder.records[1]);
  EXPECT_EQ(read.segments[1], inOrder.segments[1]);
}

TEST(BookImporter, ReportsTheCardWhereItCannotOpenAFileAgainAfterAFailedRead) {
  Card card(BookSpreadOut());
  BookImporter importer(card.storage, kBudgetWithoutPsram);
  MakeBundle(importer);
  ASSERT_TRUE(importer.BeginAdding(kBundle));
  StepThrough(importer);
  ASSERT_TRUE(importer.BeginChapter(0));
  card.storage.failReadAfter = 0;
  card.storage.failSize = true;
  StepThrough(importer);
  EXPECT_EQ(card.storage.readsFailed, 1);
  ASSERT_EQ(importer.CurrentState(), State::kFailed);
  EXPECT_EQ(importer.Failed(), Failure::kCardNotRead);
  card.storage.failSize = false;
  importer.Close();
  const Read left = ReadBundle(card.storage);
  ASSERT_TRUE(left.opened);
  EXPECT_EQ(left.records[0].state, ChapterState::kNotImported);
}

TEST(BookImporter, RecordsAsMuchOfWhatBuiltTheBundleAsFits) {
  Card card;
  BookImporter importer(card.storage, kBudgetWithoutPsram);
  ASSERT_TRUE(importer.OpenBook(kBook));
  StepThrough(importer);
  const std::string longName(bn::epub::kBundleMadeByBytes + 10, 'm');
  ASSERT_TRUE(importer.BeginBundle(kBundle, 1234, longName));
  StepThrough(importer);
  ASSERT_EQ(importer.CurrentState(), State::kBookOpen);
  const bn::epub::BundleBook& made = importer.Bundler().Book();
  EXPECT_EQ(std::string(made.madeBy.begin(), made.madeBy.end()), std::string(bn::epub::kBundleMadeByBytes, 'm'));
  EXPECT_EQ(made.epubModified, 1234U);
  EXPECT_EQ(made.textRules, bn::epub::kImportTextRules);
  EXPECT_EQ(made.importer, bn::epub::kImportVersion);
}

}  // namespace
