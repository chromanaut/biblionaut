#include "books/book_progress.h"

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>
#include <vector>

#include "book_paths.h"
#include "core/block_file.h"
#include "core/storage.h"
#include "epub/bundle.h"
#include "storage_fakes.h"

namespace {

using bn::epub::BundleChapter;
using bn::epub::BundleStatus;
using bn::epub::ChapterState;
using bn::reader::BookProgress;
using Share = BookProgress::Share;

constexpr std::string_view kPath = "/book.bundle";

// A chapter of the test's bundle: the size of its document in the EPUB, and
// what its record states.
struct Chapter {
  std::uint32_t bytes = 0;
  ChapterState state = ChapterState::kNotImported;
  std::uint32_t characters = 0;
};

Chapter NotImported(std::uint32_t bytes) { return {.bytes = bytes}; }
Chapter Whole(std::uint32_t bytes, std::uint32_t characters) {
  return {.bytes = bytes, .state = ChapterState::kWhole, .characters = characters};
}

// A bundle whose chapter records contain only a state and a number of
// characters. The bundle accepts a record without a segment.
struct ProgressFixture {
  explicit ProgressFixture(const std::vector<Chapter>& chapters) {
    EXPECT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
    Make(chapters);
    EXPECT_EQ(file.Open(storage, kPath, bn::core::OpenMode::kUpdate), bn::core::StorageStatus::kOk);
    EXPECT_EQ(bundle.Open(file), BundleStatus::kOk);
    for (std::size_t i = 0; i < chapters.size(); ++i) {
      if (chapters[i].state != ChapterState::kNotImported) {
        Commit(i, chapters[i]);
      }
    }
  }

  void Make(const std::vector<Chapter>& chapters) {
    alignas(4) std::array<std::uint8_t, bn::epub::kBundlePageBytes> makerPage{};
    std::array<std::uint8_t, 4096> makerBuffer{};
    bn::core::BlockFile made(makerBuffer);
    ASSERT_EQ(made.Open(storage, kPath, bn::core::OpenMode::kCreate), bn::core::StorageStatus::kOk);
    bn::epub::BundleMaker maker(makerPage);
    ASSERT_EQ(maker.Begin(made), BundleStatus::kOk);
    ASSERT_EQ(maker.BeginTable(bn::epub::BundleTable::kStrings), BundleStatus::kOk);
    // Four empty strings, each a length of two bytes.
    const std::array<std::uint8_t, 8> strings{};
    ASSERT_EQ(maker.Write(strings), BundleStatus::kOk);
    ASSERT_EQ(maker.BeginTable(bn::epub::BundleTable::kSpine), BundleStatus::kOk);
    for (const Chapter& chapter : chapters) {
      bn::epub::BundleFile document;
      document.entry.size = chapter.bytes;
      ASSERT_EQ(maker.WriteFile(document), BundleStatus::kOk);
    }
    ASSERT_EQ(maker.BeginTable(bn::epub::BundleTable::kPictures), BundleStatus::kOk);
    ASSERT_EQ(maker.BeginTable(bn::epub::BundleTable::kContents), BundleStatus::kOk);
    ASSERT_EQ(bn::test::WriteBlankPaths(maker, chapters.size()), BundleStatus::kOk);
    bn::epub::BundleBook book;
    book.documents = static_cast<std::uint16_t>(chapters.size());
    book.packageChecksum = 0x1234;
    ASSERT_EQ(maker.Finish(book), BundleStatus::kOk);
    while (maker.Step()) {
    }
    ASSERT_EQ(maker.Status(), BundleStatus::kOk);
    made.Close();
  }

  void Commit(std::size_t index, const Chapter& chapter) {
    BundleChapter record;
    record.state = chapter.state;
    record.characters = chapter.characters;
    EXPECT_EQ(bundle.Commit(index, record), BundleStatus::kOk);
  }

  // Runs the work for `chapter`, and checks the limit of each step. Returns how
  // many records it read.
  std::uint64_t Run(std::size_t chapter) {
    const std::uint64_t before = progress.RecordsRead();
    progress.Begin(bundle, chapter);
    EXPECT_TRUE(progress.Serves(bundle, chapter));
    for (int steps = 0; steps < 10000; ++steps) {
      const std::uint64_t at = progress.RecordsRead();
      const bool more = progress.Step();
      EXPECT_LE(progress.RecordsRead() - at, BookProgress::kRecordsPerStep);
      if (!more) {
        break;
      }
    }
    return progress.RecordsRead() - before;
  }

  bn::test::FakeStorage storage;
  std::array<std::uint8_t, 4096> buffer{};
  bn::core::BlockFile file{buffer};
  alignas(4) std::array<std::uint8_t, bn::epub::kBundlePageBytes> page{};
  bn::epub::Bundle bundle{page};
  BookProgress progress;
};

TEST(BookProgress, RoundsAPercentageDownSoThatOnlyTheWholeIsAHundred) {
  EXPECT_EQ(BookProgress::PercentOf(0, 1000), 0);
  EXPECT_EQ(BookProgress::PercentOf(9, 1000), 0);
  EXPECT_EQ(BookProgress::PercentOf(290, 1000), 29);
  EXPECT_EQ(BookProgress::PercentOf(999, 1000), 99);
  EXPECT_EQ(BookProgress::PercentOf(1000, 1000), 100);
  EXPECT_EQ(BookProgress::PercentOf(2000, 1000), 100);
  EXPECT_EQ(BookProgress::PercentOf(1, 0), std::nullopt);
  // Counts far larger than any book's.
  EXPECT_EQ(BookProgress::PercentOf(UINT64_MAX / 2, UINT64_MAX), 49);
}

TEST(BookProgress, CountsTheCharactersBeforeAPlaceOnceEveryChapterIsImported) {
  ProgressFixture fixture({Whole(900, 100),
                           Whole(900, 300),
                           {.bytes = 50, .state = ChapterState::kNotDocument},
                           {.bytes = 70, .state = ChapterState::kRefused},
                           Whole(900, 600)});
  fixture.Run(1);
  std::uint64_t left = 0;
  EXPECT_EQ(fixture.progress.ShareAt(150, &left), (Share{.percent = 25, .exact = true}));
  EXPECT_EQ(left, 750U);
  EXPECT_EQ(fixture.progress.ShareAt(300), (Share{.percent = 40, .exact = true}));
  fixture.Run(4);
  EXPECT_EQ(fixture.progress.ShareAt(599, &left), (Share{.percent = 99, .exact = true}));
  EXPECT_EQ(left, 1U);
  EXPECT_EQ(fixture.progress.ShareAt(600), (Share{.percent = 100, .exact = true}));
  fixture.Run(0);
  EXPECT_EQ(fixture.progress.ShareAt(0), (Share{.percent = 0, .exact = true}));
}

TEST(BookProgress, EstimatesTheChaptersNotImportedFromTheirDocumentsAtTheRateOfThoseImported) {
  // The imported chapters have 2,000 characters in 4,000 bytes. The other 6,000
  // bytes therefore count as 3,000 characters.
  ProgressFixture fixture({Whole(1000, 500), NotImported(2000), Whole(3000, 1500), NotImported(4000)});
  fixture.Run(2);
  // The chapters before the third have 500 characters, and 2,000 bytes that
  // count as 1,000 characters.
  std::uint64_t left = 0;
  EXPECT_EQ(fixture.progress.ShareAt(750, &left), (Share{.percent = 45, .exact = false}));
  EXPECT_EQ(left, 2750U);
  EXPECT_EQ(fixture.progress.ShareAt(1500), (Share{.percent = 60, .exact = false}));
  fixture.Run(0);
  EXPECT_EQ(fixture.progress.ShareAt(500), (Share{.percent = 10, .exact = false}));
}

TEST(BookProgress, SetsTheRateFromAChapterCutShortAndNotFromOneRefused) {
  // The first chapter has half a character per byte. The refused chapter has
  // bytes but no characters, and must not lower that rate.
  ProgressFixture fixture({{.bytes = 1000, .state = ChapterState::kCutShort, .characters = 500},
                           {.bytes = 5000, .state = ChapterState::kRefused},
                           NotImported(1000)});
  fixture.Run(0);
  // The last chapter counts as 500 characters.
  EXPECT_EQ(fixture.progress.ShareAt(500), (Share{.percent = 50, .exact = false}));
}

TEST(BookProgress, CountsAByteAsACharacterWhereNoChapterImportedWithTextHasBytes) {
  ProgressFixture fixture({Whole(0, 100), NotImported(300)});
  fixture.Run(0);
  EXPECT_EQ(fixture.progress.ShareAt(100), (Share{.percent = 25, .exact = false}));
}

TEST(BookProgress, EstimatesFromCountsFarLargerThanABooksWithoutOverflowing) {
  // The sums of these sizes need more than 32 bits. ShareAt() drops their
  // lowest bits, which can lower the share by one percent.
  ProgressFixture fixture(
      {Whole(UINT32_MAX, UINT32_MAX), NotImported(UINT32_MAX), NotImported(UINT32_MAX), NotImported(UINT32_MAX)});
  const auto near = [](std::optional<Share> share, std::uint8_t percent) {
    return share && !share->exact && share->percent <= percent && share->percent + 1 >= percent;
  };
  fixture.Run(2);
  EXPECT_TRUE(near(fixture.progress.ShareAt(0), 50));
  fixture.Run(0);
  EXPECT_TRUE(near(fixture.progress.ShareAt(UINT32_MAX), 25));
  fixture.Run(3);
  EXPECT_TRUE(near(fixture.progress.ShareAt(UINT32_MAX), 100));
}

TEST(BookProgress, ReadsOnlyTheChaptersBetweenTwoChaptersOfTheBundleAsItWas) {
  for (const bool exact : {true, false}) {
    // For the estimate, every tenth chapter is not imported.
    std::vector<Chapter> chapters;
    chapters.reserve(100);
    for (std::size_t i = 0; i < 100; ++i) {
      chapters.push_back(!exact && i % 10 == 5 ? NotImported(20) : Whole(20, 10));
    }
    ProgressFixture fixture(chapters);
    const std::uint64_t first = fixture.Run(50);
    // An exact share reads the 50 earlier chapters. An estimate reads the
    // chapter record and the spine record of all 100.
    EXPECT_EQ(first, exact ? 50U : 200U) << exact;
    const std::optional<Share> at50 = fixture.progress.ShareAt(0);
    EXPECT_EQ(fixture.Run(51), 1U) << exact;
    EXPECT_EQ(fixture.progress.ShareAt(0), (Share{.percent = 51, .exact = exact})) << exact;
    // In the estimate, chapter 45 is not imported, so it also needs its spine
    // record.
    EXPECT_EQ(fixture.Run(45), exact ? 6U : 7U) << exact;
    EXPECT_EQ(fixture.progress.ShareAt(0), (Share{.percent = 45, .exact = exact})) << exact;
    EXPECT_EQ(fixture.Run(50), exact ? 5U : 6U) << exact;
    EXPECT_EQ(fixture.progress.ShareAt(0), at50) << exact;
    EXPECT_EQ(fixture.Run(50), 0U) << exact;
  }
}

TEST(BookProgress, UpdatesBothSidesOfTheCurrentChapterWithoutRereadingTheSpine) {
  ProgressFixture fixture({NotImported(200), Whole(100, 50), NotImported(100)});
  fixture.Run(1);
  EXPECT_EQ(fixture.progress.ShareAt(20), (Share{.percent = 60, .exact = false}));
  fixture.Commit(0, Whole(200, 250));
  fixture.progress.Imported(fixture.bundle, 0, {.state = ChapterState::kWhole, .characters = 250}, 200);
  EXPECT_EQ(fixture.Run(1), 0U);
  EXPECT_EQ(fixture.progress.ShareAt(20), (Share{.percent = 67, .exact = false}));
  fixture.Commit(2, Whole(100, 150));
  fixture.progress.Imported(fixture.bundle, 2, {.state = ChapterState::kWhole, .characters = 150}, 100);
  EXPECT_EQ(fixture.Run(1), 0U);
  EXPECT_EQ(fixture.progress.ShareAt(20), (Share{.percent = 60, .exact = true}));
}

TEST(BookProgress, CountsAChapterOfWhichOnlyTheStartIsImportedByItsDocument) {
  const Chapter started{.bytes = 1000, .state = ChapterState::kStarted, .characters = 40};
  ProgressFixture fixture({started, Whole(1000, 500), started});
  // Each of the other two chapters counts as 500 characters, as if none of it
  // were imported.
  fixture.Run(1);
  EXPECT_EQ(fixture.progress.ShareAt(250), (Share{.percent = 50, .exact = false}));
  fixture.Run(0);
  EXPECT_EQ(fixture.progress.ShareAt(250), (Share{.percent = 16, .exact = false}));
  // Moves past a chapter of which only the start is imported.
  fixture.Run(1);
  EXPECT_EQ(fixture.progress.ShareAt(0), (Share{.percent = 33, .exact = false}));
}

TEST(BookProgress, KeepsItsEstimateWhereTheStartOfAChapterIsImportedAndThenAllOfIt) {
  ProgressFixture fixture({NotImported(200), Whole(100, 50), NotImported(100)});
  fixture.Run(1);
  const Chapter started{.bytes = 200, .state = ChapterState::kStarted, .characters = 30};
  fixture.Commit(0, started);
  fixture.progress.Imported(fixture.bundle, 0, {.state = started.state, .characters = started.characters}, 200);
  EXPECT_EQ(fixture.Run(1), 0U);
  EXPECT_EQ(fixture.progress.ShareAt(20), (Share{.percent = 60, .exact = false}));
  fixture.Commit(0, Whole(200, 250));
  fixture.progress.Imported(fixture.bundle, 0, {.state = ChapterState::kWhole, .characters = 250}, 200);
  EXPECT_EQ(fixture.Run(1), 0U);
  EXPECT_EQ(fixture.progress.ShareAt(20), (Share{.percent = 67, .exact = false}));
}

TEST(BookProgress, BeginsAgainOnceTheImporterCommitsAChapter) {
  ProgressFixture fixture({Whole(1000, 500), NotImported(1000)});
  fixture.Run(0);
  EXPECT_EQ(fixture.progress.ShareAt(500), (Share{.percent = 50, .exact = false}));
  fixture.Commit(1, Whole(1000, 1500));
  EXPECT_FALSE(fixture.progress.Serves(fixture.bundle, 0));
  EXPECT_EQ(fixture.progress.ShareAt(500), std::nullopt);
  EXPECT_EQ(fixture.Run(0), 0U);  // Chapter 0 has no earlier chapter to read.
  EXPECT_EQ(fixture.progress.ShareAt(500), (Share{.percent = 25, .exact = true}));
  fixture.progress.Forget();
  EXPECT_FALSE(fixture.progress.Serves(fixture.bundle, 0));
  EXPECT_EQ(fixture.progress.ShareAt(500), std::nullopt);
}

TEST(BookProgress, ReadsAtMostThirtyTwoRecordsInAStepAndHasNoShareMeanwhile) {
  // Enough chapters for two runs.
  static_assert(BookProgress::kRunChapters < 200);
  std::vector<Chapter> chapters(200, NotImported(10));
  chapters[0] = Whole(10, 10);
  ProgressFixture fixture(chapters);
  fixture.progress.Begin(fixture.bundle, 0);
  EXPECT_EQ(fixture.progress.ShareAt(0), std::nullopt);
  EXPECT_EQ(fixture.Run(0), 400U);
  EXPECT_EQ(fixture.progress.ShareAt(10), (Share{.percent = 0, .exact = false}));
}

TEST(BookProgress, HasNoShareWhereTheCardFailsARead) {
  ProgressFixture fixture({Whole(1000, 500), NotImported(1000)});
  fixture.storage.failReads = true;
  fixture.Run(1);
  EXPECT_EQ(fixture.progress.ShareAt(0), std::nullopt);
  // The next Run() begins again, once the file is open again.
  EXPECT_FALSE(fixture.progress.Serves(fixture.bundle, 1));
  fixture.storage.failReads = false;
  ASSERT_EQ(fixture.file.Reopen(fixture.storage, kPath), bn::core::StorageStatus::kOk);
  fixture.Run(1);
  EXPECT_EQ(fixture.progress.ShareAt(0), (Share{.percent = 50, .exact = false}));
}

}  // namespace
