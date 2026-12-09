#include "reader/book_importer.h"

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "core/block_file.h"
#include "core/storage.h"
#include "epub/bundle.h"
#include "epub/memory_budget.h"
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
  Card() {
    EXPECT_EQ(storage.Start(), StorageStatus::kOk);
    storage.Put(std::string(kBook), Epub(BookOfEveryKind(40)));
    storage.Put("/imported/.keep", {});
  }
  FakeStorage storage;
};

// Steps until there is no more; returns how many steps that took.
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
    BundleChapter record;
    EXPECT_EQ(bundle.ReadChapter(chapter, record), BundleStatus::kOk);
    read.records.push_back(record);
    const auto segment = std::span(bytes).subspan(record.segmentOffset, record.segmentBytes);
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
  BundleChapter record;
  ASSERT_EQ(importer.Bundle().ReadChapter(4, record), BundleStatus::kOk);
  EXPECT_EQ(record, importer.Record());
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
  EXPECT_STREQ(BookImporter::FailureName(importer.Failed()), "it cannot be opened");
  EXPECT_STREQ(importer.FailedStatus(), "not found");

  EXPECT_FALSE(importer.OpenBook("/books/none.epub"));
  EXPECT_EQ(importer.Failed(), Failure::kNotZip);
  EXPECT_STREQ(BookImporter::FailureName(importer.Failed()), "it is not a ZIP file that can be read");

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
  EXPECT_STREQ(BookImporter::FailureName(importer.Failed()), "it is not the EPUB its bundle was made of");
  EXPECT_STREQ(importer.FailedStatus(), "not as long as its bundle says");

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
  EXPECT_STREQ(importer.FailedStatus(), "its directory is not the one its bundle says");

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
