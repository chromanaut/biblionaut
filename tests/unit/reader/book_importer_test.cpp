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

// Opens the book and makes its bundle.
void MakeBundle(BookImporter& importer) {
  ASSERT_TRUE(importer.OpenBook(kBook));
  StepThrough(importer);
  ASSERT_EQ(importer.CurrentState(), State::kBookOpen);
  ASSERT_TRUE(importer.BeginBundle(kBundle, 7, "a test"));
  StepThrough(importer);
  ASSERT_EQ(importer.CurrentState(), State::kBookOpen);
}

// Imports `chapter` of the bundle open to be added to, to its commit.
void ImportChapter(BookImporter& importer, std::size_t chapter) {
  ASSERT_TRUE(importer.BeginChapter(chapter));
  StepThrough(importer);
  ASSERT_EQ(importer.CurrentState(), State::kAdding) << BookImporter::FailureName(importer.Failed());
}

// The bundle's records, and each chapter's segment, as something that
// only reads it would find them.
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

// A record as it would be wherever its segment were in the file.
BundleChapter Placeless(BundleChapter record) {
  record.segmentOffset = 0;
  return record;
}

// What importing every chapter in order comes to.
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

TEST(BookImporter, MakesABundleAndImportsEveryChapter) {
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

TEST(BookImporter, ImportsTheChaptersInWhateverOrderTheyAreAskedFor) {
  const Read inOrder = InOrder();
  ASSERT_EQ(inOrder.records.size(), kChapters);

  // Last first, as a reader opens a book at the place saved and imports the
  // chapters before it afterwards.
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
  // The last went first.
  EXPECT_LT(read.records[4].segmentOffset, read.records[0].segmentOffset);
}

TEST(BookImporter, AddsToABundleMadeBefore) {
  const Read inOrder = InOrder();
  ASSERT_EQ(inOrder.records.size(), kChapters);
  Card card;
  {
    BookImporter maker(card.storage, kBudgetWithoutPsram);
    MakeBundle(maker);
  }
  // One chapter at a time, each by an importer of its own, as a reader
  // that gives up the importer's memory between chapters would.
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

TEST(BookImporter, ImportsEachBookByItsOwnSheets) {
  const Read inOrder = InOrder();
  ASSERT_EQ(inOrder.records.size(), kChapters);

  // Another book first, whose sheet has the same name and says other things.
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

  // Then the book, by the same importer.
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

TEST(BookImporter, MayBeGivenUpBetweenAnyTwoStepsOfAChapter) {
  const Read inOrder = InOrder();
  ASSERT_EQ(inOrder.records.size(), kChapters);

  // How many steps chapter 4 takes, its commit with it, after chapter 0
  // as below: what a chapter takes goes by what was imported before it.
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

    // The bundle opens, with the chapter before as it was, and the one
    // given up committed or not.
    const Read given = ReadBundle(card.storage);
    ASSERT_TRUE(given.opened) << "given up after " << givenUpAfter;
    EXPECT_EQ(Placeless(given.records[0]), Placeless(inOrder.records[0]));
    EXPECT_TRUE(given.records[4].state == ChapterState::kNotImported ||
                Placeless(given.records[4]) == Placeless(inOrder.records[4]))
        << "given up after " << givenUpAfter;

    // And it is imported again as if nothing had happened.
    ASSERT_TRUE(importer.OpenBook(kBook));
    StepThrough(importer);
    ASSERT_TRUE(importer.BeginAdding(kBundle));
    StepThrough(importer);
    ImportChapter(importer, 4);
    importer.Close();
    const Read read = ReadBundle(card.storage);
    ASSERT_TRUE(read.opened);
    EXPECT_EQ(Placeless(read.records[4]), Placeless(inOrder.records[4])) << "given up after " << givenUpAfter;
    EXPECT_EQ(read.segments[4], inOrder.segments[4]) << "given up after " << givenUpAfter;
  }
}

// Chapter 0 of the book spread out, as the importer imports it from a card
// that fails no read.
Read SpreadOutRead() {
  Card card(BookSpreadOut());
  BookImporter importer(card.storage, kBudgetWithoutPsram);
  MakeBundle(importer);
  EXPECT_TRUE(importer.BeginAdding(kBundle));
  StepThrough(importer);
  ImportChapter(importer, 0);
  EXPECT_FALSE(importer.ChapterBegunAgain());
  importer.Close();
  return ReadBundle(card.storage);
}

// Imports chapter 0 of the book spread out, which has a style sheet and two
// pictures, once for each read of storage that the import makes. Each time,
// the card fails `count` reads in a row, beginning with that read. Calls
// `check` with the card, the importer and which read failed first, and returns
// how many imports had a failed read.
template <typename Check>
int FailEachReadOfAChapter(int count, Check check) {
  int failed = 0;
  for (int after = 0; after < 1000; ++after) {
    Card card(BookSpreadOut());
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

TEST(BookImporter, ImportsAChapterAgainWhenTheCardFailsOneRead) {
  const Read whole = SpreadOutRead();
  ASSERT_EQ(whole.records.size(), kChapters);
  ASSERT_EQ(whole.records[0].state, ChapterState::kWhole);
  int again = 0;
  const int failed = FailEachReadOfAChapter(1, [&](Card& card, BookImporter& importer, int after) {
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
  // The reads of the document's head, of its sheet, of the document and of
  // its pictures.
  EXPECT_GE(again, 4);
  EXPECT_GE(failed, again);
}

TEST(BookImporter, CommitsNothingForAChapterWhenTheCardFailsTwoReads) {
  const Read whole = SpreadOutRead();
  ASSERT_EQ(whole.records.size(), kChapters);
  int notRead = 0;
  FailEachReadOfAChapter(2, [&](Card& card, BookImporter& importer, int after) {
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

TEST(BookImporter, ReadsABundleAsWhatOnlyReadsOneWould) {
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
  // Nothing is added to it while it is open to be read.
  EXPECT_FALSE(importer.BeginChapter(0));
  EXPECT_EQ(importer.Failed(), Failure::kOutOfTurn);
}

TEST(BookImporter, SaysWhatFailedAndWhy) {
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

  // Nothing is asked of it out of turn.
  importer.Close();
  EXPECT_FALSE(importer.BeginBundle(kBundle, 0, "a test"));
  EXPECT_EQ(importer.Failed(), Failure::kOutOfTurn);
  EXPECT_FALSE(importer.Step());

  // A bundle that is not there is not added to; one is, once it is made.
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

  // A chapter the book has not got.
  EXPECT_FALSE(importer.BeginChapter(kChapters));
  EXPECT_EQ(importer.Failed(), Failure::kSpine);

  // A bundle whose file cannot be made.
  importer.Close();
  ASSERT_TRUE(importer.OpenBook(kBook));
  StepThrough(importer);
  EXPECT_FALSE(importer.BeginBundle("/no-folder/a.bundle", 0, "a test"));
  EXPECT_EQ(importer.Failed(), Failure::kBundleNotCreated);
  EXPECT_FALSE(card.storage.Has("/no-folder/a.bundle"));
}

TEST(BookImporter, OpensAnEpubToAddToABundleOnlyIfItIsTheOneTheBundleWasMadeOf) {
  Card card;
  BookImporter importer(card.storage, kBudgetWithoutPsram);
  MakeBundle(importer);
  const bn::epub::BundleBook of = importer.Bundler().Book();
  importer.Close();

  // Another book, of another length: refused at once.
  card.storage.Put("/books/shorter.epub", Epub(BookOfEveryKind(3)));
  EXPECT_FALSE(importer.OpenBookOf("/books/shorter.epub", of));
  EXPECT_EQ(importer.Failed(), Failure::kNotTheBook);
  EXPECT_STREQ(BookImporter::FailureName(importer.Failed()), "it is not the EPUB its bundle was made of");
  EXPECT_STREQ(importer.FailedStatus(), "not as long as its bundle says");

  // The same files in another order: as long, and refused once its
  // directory is summed.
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

  // The book itself: opened, and its bundle added to.
  ASSERT_TRUE(importer.OpenBookOf(kBook, of));
  StepThrough(importer);
  ASSERT_EQ(importer.CurrentState(), State::kBookOpen);
  EXPECT_EQ(importer.Failed(), Failure::kNone);
  ASSERT_TRUE(importer.BeginAdding(kBundle));
  StepThrough(importer);
  ImportChapter(importer, 4);
  EXPECT_EQ(importer.Record().blocks, 40U);
}

TEST(BookImporter, SaysWhatMadeTheBundleAsMuchAsItHasRoomFor) {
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
