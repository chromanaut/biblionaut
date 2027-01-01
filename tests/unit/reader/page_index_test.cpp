#include "books/page_index.h"

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "books/card_paths.h"
#include "books/page_count.h"
#include "books/trace_ids.h"
#include "core/checksum.h"
#include "core/endian.h"
#include "core/storage.h"
#include "core/trace.h"
#include "layout/chapter_lines.h"
#include "page_index_step.h"
#include "storage_fakes.h"
#include "trace_fakes.h"

namespace bn::reader {
namespace {

using core::StorageStatus;
using layout::ChapterPage;
using layout::ChapterPlace;
using test::FakeStorage;
using Status = PageIndexStatus;

constexpr std::string_view kPath = "/books/A.epub";
constexpr PageIndexEntry kEntry{.documents = 5, .chapter = 1, .blocks = 3, .key = {.layout = 7, .chapter = 11}};

ChapterPage Page(std::uint32_t block, std::uint32_t next) {
  return {.found = true, .first = {.block = block}, .next = {.block = next}, .lines = 1};
}

void Count(PageCount& count, PageIndexEntry entry) {
  count.Begin(entry.chapter);
  for (std::uint32_t i = 0; i < entry.blocks; ++i) {
    count.Add({}, Page(i, i + 1), {.block = entry.blocks});
  }
}

class PageIndexTest : public testing::Test {
 protected:
  void SetUp() override { ASSERT_EQ(card_.Start(), StorageStatus::kOk); }

  // Finishes an operation, and checks the reads, writes, and syncs of each
  // step.
  Status Complete(Status status) {
    for (int i = 0; i < 1100 && status == Status::kMore; ++i) {
      bool held = false;
      status = test::StepPageIndex(index_, card_, held);
      EXPECT_TRUE(held) << "a step did more than one transfer or sync, or moved more than two sectors";
    }
    EXPECT_NE(status, Status::kMore);
    return status;
  }
  Status Save(PageIndexEntry entry, std::string_view book = kPath) {
    Count(count_, entry);
    return Complete(index_.Save(book, entry, count_));
  }
  Status Load(PageIndexEntry entry, std::string_view book = kPath) {
    count_.Reset();
    const Status result = Complete(index_.Load(book, entry, count_));
    EXPECT_EQ(card_.OpenCount(), 0);
    EXPECT_EQ(count_.Done(), result == Status::kOk);
    EXPECT_EQ(count_.Chapter().has_value(), result == Status::kOk);
    return result;
  }
  FakeStorage card_;
  PageIndex index_{card_};
  PageCount count_;
  const std::string path_ = PageIndexPath(kPath, kEntry.documents, kEntry.key.layout);
};

TEST_F(PageIndexTest, ProfilesOnlyTheStepsTakenWhenOpeningTheIndex) {
  test::TraceFixture<16> trace;
  using Spans = std::vector<core::SpanId>;
  const auto expect = [&](const Spans& expected) {
    std::array<core::TraceRecord, 16> records{};
    Spans actual;
    for (const auto& record : std::span{records}.first(trace.tracer.Drain(records))) {
      actual.push_back(record.id);
    }
    EXPECT_EQ(actual, BN_TRACE_LEVEL >= 3 ? expected : Spans{});
  };

  EXPECT_EQ(index_.Save(kPath, kEntry, count_), Status::kInvalid);
  expect({kSpanPageIndexValidate});
  EXPECT_EQ(Load(kEntry), Status::kMiss);
  expect({kSpanPageIndexOpenRead});

  card_.refusedDirectory = kPageIndexFolder;
  EXPECT_EQ(Save(kEntry), Status::kStoreFailed);
  expect({kSpanPageIndexValidate, kSpanPageIndexOpenUpdate, kSpanPageIndexMakeDirectories});
  card_.refusedDirectory.clear();
  ASSERT_EQ(Save(kEntry), Status::kOk);
  expect({kSpanPageIndexValidate, kSpanPageIndexOpenUpdate, kSpanPageIndexMakeDirectories, kSpanPageIndexCreate});

  auto next = kEntry;
  ++next.chapter;
  ASSERT_EQ(Save(next), Status::kOk);
  expect({kSpanPageIndexValidate, kSpanPageIndexOpenUpdate});
  EXPECT_EQ(Load(kEntry), Status::kOk);
  expect({kSpanPageIndexOpenRead});
}

TEST_F(PageIndexTest, SeparatesBooksLayoutsAndSpinesAndChecksChapterIdentity) {
  EXPECT_EQ(Load(kEntry), Status::kMiss);
  EXPECT_FALSE(card_.Has(path_));
  ASSERT_EQ(Save(kEntry), Status::kOk);
  auto changed = kEntry;
  changed.key.chapter++;
  EXPECT_EQ(Load(changed), Status::kMiss);
  changed = kEntry;
  changed.blocks++;
  EXPECT_EQ(Load(changed), Status::kMiss);
  changed = kEntry;
  changed.documents++;
  EXPECT_EQ(Load(changed), Status::kMiss);
  EXPECT_EQ(Load(kEntry, "/other/A.epub"), Status::kMiss);
  changed = kEntry;
  changed.key.layout++;
  EXPECT_EQ(Load(changed), Status::kMiss);
  ASSERT_EQ(Save(changed), Status::kOk);
  card_.PowerOff();
  card_.PowerOn();
  EXPECT_EQ(Load(kEntry), Status::kOk);
  EXPECT_EQ(Load(changed), Status::kOk);
  EXPECT_TRUE(core::IsStoragePath(PageIndexPath("/books/" + std::string(240, 'x') + ".epub", 65535, 0)));
}

TEST_F(PageIndexTest, RejectsInvalidRequestsAndNeverOverwritesAnActiveCount) {
  EXPECT_EQ(index_.Save(kPath, kEntry, count_), Status::kInvalid);
  count_.Begin(1);
  count_.Add({}, Page(0, 1), {.block = 3});
  EXPECT_EQ(index_.Save(kPath, kEntry, count_), Status::kInvalid);
  EXPECT_EQ(index_.Load(kPath, kEntry, count_), Status::kInvalid);
  EXPECT_EQ(count_.Pages(), 1U);
  Count(count_, kEntry);
  auto wrong = kEntry;
  wrong.chapter++;
  EXPECT_EQ(index_.Save(kPath, wrong, count_), Status::kInvalid);
  wrong = kEntry;
  wrong.blocks++;
  EXPECT_EQ(index_.Save(kPath, wrong, count_), Status::kInvalid);
  EXPECT_EQ(index_.Save("bad", kEntry, count_), Status::kInvalid);
  wrong = kEntry;
  wrong.documents = 1;
  EXPECT_EQ(Load(wrong), Status::kInvalid);
  EXPECT_TRUE(card_.written.empty());
  EXPECT_FALSE(card_.Has(path_));
}

TEST_F(PageIndexTest, RestoresAllSpacingsAndForgetsTemporaryStarts) {
  auto entry = kEntry;
  entry.key = {};
  // This page has a number only if the count knows that the second page begins
  // at block 1. The index does not save that start of a long chapter.
  ChapterPage between = Page(1, 1);
  between.next.into = 1;
  for (const std::uint32_t pages : {1U, 120U, 121U, 1024U, 1025U, 1920U, 1921U, 3840U, 3841U, 7680U, 7681U, 15360U}) {
    SCOPED_TRACE(pages);
    entry.blocks = pages;
    Count(count_, entry);
    if (pages > 1024) {
      count_.Remember(Page(0, 1));
      ASSERT_TRUE(count_.NumberOf(1, between));
      count_.LayoutFailed();
      ASSERT_TRUE(count_.Paused());
    }
    ASSERT_EQ(Complete(index_.Save(kPath, entry, count_)), Status::kOk);
    ASSERT_EQ(Load(entry), Status::kOk);
    EXPECT_FALSE(count_.Paused());
    EXPECT_EQ(count_.Pages(), pages);
    if (pages > 1024) {
      EXPECT_FALSE(count_.NumberOf(1, between));
    }
    const ChapterPlace target{.block = pages - 1};
    int work = 0;
    while (const auto next = count_.Next(target)) {
      ASSERT_LE(++work, 30);
      count_.Add(target, Page(next->first.block, next->first.block + 1), {.block = pages});
    }
    const auto number = count_.NumberOf(1, Page(pages - 1, pages));
    if (!number) {
      FAIL() << "missing final page";
    }
    EXPECT_EQ(number->page, pages);
    EXPECT_EQ(number->pages, pages);
    const auto writes = card_.written.size();
    EXPECT_EQ(Complete(index_.Save(kPath, entry, count_)), Status::kOk);
    EXPECT_EQ(card_.written.size(), writes);
  }
}

TEST_F(PageIndexTest, ChecksKnownBoundariesAsTheViewerUsesThem) {
  count_.Begin(1);
  count_.Add({}, {.found = true, .first = {.into = 4}, .next = {.block = 2}, .lines = 1}, {.block = 3});
  count_.Add({}, Page(2, 3), {.block = 3});
  ASSERT_EQ(Complete(index_.Save(kPath, kEntry, count_)), Status::kOk);
  ASSERT_EQ(Load(kEntry), Status::kOk);
  EXPECT_FALSE(count_.NumberOf(1, Page(0, 2)));
  EXPECT_FALSE(count_.Fits(Page(0, 2)));
  EXPECT_TRUE(count_.Fits(Page(1, 3)));
  EXPECT_TRUE(count_.Fits(Page(2, 3)));
  auto page = Page(0, 1);
  page.first.into = 4;
  EXPECT_FALSE(count_.Fits(page));
  page.filledDown = false;
  EXPECT_TRUE(count_.Fits(page));
  page.filledDown = true;
  page.cutShort = true;
  EXPECT_TRUE(count_.Fits(page));

  auto sparse = kEntry;
  sparse.blocks = 3841;
  ASSERT_EQ(Save(sparse), Status::kOk);
  ASSERT_EQ(Load(sparse), Status::kOk);
  EXPECT_FALSE(count_.Fits(Page(0, 8)));
  EXPECT_TRUE(count_.Fits(Page(0, 1)));
  count_.Remember(Page(0, 1));
  EXPECT_TRUE(count_.NumberOf(1, Page(0, 1)));
  EXPECT_FALSE(count_.Fits(Page(0, 2)));
  EXPECT_FALSE(count_.Fits(Page(1, 8)));
}

TEST_F(PageIndexTest, OneDirectoryReadAndOneRecordReadEvenPastTheFirstGroupAnd64KiB) {
  PageIndexEntry entry{.documents = 455, .blocks = 30, .key = {}};
  for (std::size_t i = 0; i < 455; ++i) {
    entry.chapter = i;
    ASSERT_EQ(Save(entry), Status::kOk);
  }
  card_.reads.clear();
  const auto writes = card_.written.size();
  for (std::size_t i = 0; i < 455; ++i) {
    entry.chapter = i;
    ASSERT_EQ(Load(entry), Status::kOk);
    ASSERT_EQ(count_.Pages(), 30U);
    ASSERT_EQ(card_.reads.size(), (i + 1) * 2);
    EXPECT_EQ(card_.reads[i * 2].size, 1024U);
    EXPECT_EQ(card_.reads[i * 2 + 1].size, 512U);
  }
  EXPECT_EQ(card_.written.size(), writes);
}

void Reseal(std::span<std::uint8_t> bytes, std::size_t at) {
  core::StoreLe32(bytes, at + 508, core::Crc32(bytes.subspan(at, 508)));
}

TEST_F(PageIndexTest, SummariesValidateAcrossSectorsAndDoNotGuessInsideAGap) {
  auto entry = kEntry;
  entry.blocks = 1026;
  ASSERT_EQ(Save(entry), Status::kOk);
  PageSummary summary;
  const auto read = [&](ChapterPlace cut) { return Complete(index_.Summarize(kPath, entry, cut, summary)); };
  ASSERT_EQ(read({.block = 240}), Status::kOk);
  EXPECT_EQ(summary.pages, 1026U);
  EXPECT_EQ(summary.before, 240U);
  ASSERT_EQ(read({.block = 241}), Status::kOk);
  EXPECT_EQ(summary.least, 241U);
  EXPECT_EQ(summary.most, 242U);
  EXPECT_FALSE(count_.AllowsRank({.block = 241}, 240));
  EXPECT_FALSE(count_.AllowsRank({.block = 241}, 243));
  EXPECT_TRUE(count_.AllowsRank({.block = 241}, 241));
  EXPECT_FALSE(summary.before);
  ASSERT_EQ(read({.block = 1026}), Status::kOk);
  EXPECT_EQ(summary.before, 1026U);
  EXPECT_TRUE(count_.Done());
  ASSERT_EQ(index_.Summarize(kPath, entry, {}, summary), Status::kMore);
  ASSERT_EQ(index_.Step(), Status::kMore);
  ASSERT_EQ(index_.Step(), Status::kMore);
  index_.Cancel();
  EXPECT_EQ(summary.pages, 0U);
  EXPECT_FALSE(summary.before);
  auto& bytes = card_.entries.at(path_).data;
  constexpr std::size_t kSecond = 1024 + 512;
  // The start is one character after the previous one, but the two pages between
  // them need at least two characters.
  core::StoreLe32(bytes, kSecond + 28, (238U << 14U) + 1U);
  Reseal(bytes, kSecond);
  EXPECT_EQ(read({}), Status::kMiss);
  EXPECT_EQ(summary.pages, 0U);
  EXPECT_FALSE(summary.before);
  EXPECT_EQ(Load(entry), Status::kMiss);
}

TEST_F(PageIndexTest, SummariesCountOnlyStartsStrictlyBeforeTheHeading) {
  ASSERT_EQ(Save(kEntry), Status::kOk);
  PageSummary summary;
  ASSERT_EQ(Complete(index_.Summarize(kPath, kEntry, {.block = 1}, summary)), Status::kOk);
  EXPECT_EQ(summary.before, 1U);
  ASSERT_EQ(Complete(index_.Summarize(kPath, kEntry, {.block = 1, .into = 1}, summary)), Status::kOk);
  EXPECT_EQ(summary.before, 2U);
  auto stale = kEntry;
  ++stale.key.chapter;
  EXPECT_EQ(Complete(index_.Summarize(kPath, stale, {}, summary)), Status::kMiss);
  EXPECT_EQ(summary.pages, 0U);
  EXPECT_FALSE(summary.before);
}

TEST_F(PageIndexTest, SummariesOfOneChapterAfterAnotherOpenTheFileOnce) {
  PageIndexEntry entry{.documents = 200, .blocks = 30, .key = {.layout = 7, .chapter = 11}};
  const auto blocks = [](std::size_t chapter) { return 30 + static_cast<std::uint32_t>(chapter % 100); };
  for (const std::size_t chapter : {0U, 1U, 2U, 130U}) {
    entry.chapter = chapter;
    entry.blocks = blocks(chapter);
    ASSERT_EQ(Save(entry), Status::kOk);
  }
  PageSummary summary;
  const auto read = [&](std::size_t chapter, int opens, std::size_t reads) {
    SCOPED_TRACE(chapter);
    entry.chapter = chapter;
    entry.blocks = blocks(chapter);
    const int opened = card_.opens;
    card_.reads.clear();
    const auto status = Complete(index_.Summarize(kPath, entry, {}, summary));
    EXPECT_EQ(card_.opens - opened, opens);
    EXPECT_EQ(card_.reads.size(), reads);
    EXPECT_EQ(summary.pages, status == Status::kOk ? entry.blocks : 0U);
    return status;
  };
  // The first summary reads the directory pair and the record.
  EXPECT_EQ(read(0, 1, 2), Status::kOk);
  EXPECT_EQ(read(1, 0, 1), Status::kOk);
  EXPECT_EQ(read(3, 0, 0), Status::kMiss);
  EXPECT_EQ(read(2, 0, 1), Status::kOk);
  EXPECT_EQ(read(130, 0, 2), Status::kOk);
  EXPECT_EQ(read(2, 0, 2), Status::kOk);
  // The file of another layout does not exist.
  entry.key.layout = 8;
  EXPECT_EQ(read(2, 0, 0), Status::kMiss);
  entry.key.layout = 7;
  EXPECT_EQ(read(2, 1, 2), Status::kOk);
  // An invalid request closes the file.
  entry.blocks = 0;
  EXPECT_EQ(index_.Summarize(kPath, entry, {}, summary), Status::kInvalid);
  EXPECT_EQ(card_.OpenCount(), 0);
  // A failed read, a save, and a load close the file.
  EXPECT_EQ(read(1, 1, 2), Status::kOk);
  card_.failReads = true;
  EXPECT_EQ(Complete(index_.Summarize(kPath, entry, {}, summary)), Status::kStoreFailed);
  card_.failReads = false;
  EXPECT_EQ(card_.OpenCount(), 0);
  EXPECT_EQ(read(1, 1, 2), Status::kOk);
  entry.chapter = 3;
  EXPECT_EQ(Save(entry), Status::kOk);
  EXPECT_EQ(card_.OpenCount(), 0);
  EXPECT_EQ(read(1, 1, 2), Status::kOk);
  entry.chapter = 3;
  EXPECT_EQ(Load(entry), Status::kOk);
  EXPECT_EQ(read(1, 1, 2), Status::kOk);
  index_.Cancel();
  EXPECT_EQ(card_.OpenCount(), 0);
}

TEST_F(PageIndexTest, RejectsBadOffsetsHeadersAndStartsEvenWithGoodChecksums) {
  ASSERT_EQ(Save(kEntry), Status::kOk);
  auto& bytes = card_.entries.at(path_).data;
  const auto original = bytes;
  for (const auto offset : {0U, 512U, 1025U, 1536U, 0xFFFFFE00U}) {
    bytes = original;
    core::StoreLe32(bytes, 16, offset);
    Reseal(bytes, 0);
    EXPECT_EQ(Load(kEntry), Status::kMiss);
  }
  constexpr std::size_t kAt = 1024;
  for (const auto field : {0U, 4U, 6U, 8U, 12U, 16U, 20U, 24U}) {
    bytes = original;
    bytes[kAt + field] ^= 1U;
    Reseal(bytes, kAt);
    EXPECT_EQ(Load(kEntry), Status::kMiss);
  }
  for (const auto pages : {0U, 15361U, 65535U}) {
    bytes = original;
    core::StoreLe16(bytes, kAt + 26, static_cast<std::uint16_t>(pages));
    Reseal(bytes, kAt);
    EXPECT_EQ(Load(kEntry), Status::kMiss);
  }
  for (const auto start : {0U, 8192U, 2U << 14U, 3U << 14U, 0xFFFFFFFFU}) {
    bytes = original;
    core::StoreLe32(bytes, kAt + 32, start);
    Reseal(bytes, kAt);
    EXPECT_EQ(Load(kEntry), Status::kMiss);
  }
}

TEST_F(PageIndexTest, ATruncatedOrDamagedRecordLeavesItsNeighborReadableAndCanBeReplaced) {
  ASSERT_EQ(Save(kEntry), Status::kOk);
  auto other = kEntry;
  other.chapter++;
  other.blocks = 1024;
  ASSERT_EQ(Save(other), Status::kOk);
  auto& bytes = card_.entries.at(path_).data;
  bytes.back() ^= 1U;
  EXPECT_EQ(Load(other), Status::kMiss);
  EXPECT_EQ(Load(kEntry), Status::kOk);
  bytes.resize(bytes.size() - 71);
  EXPECT_EQ(Load(other), Status::kMiss);
  EXPECT_EQ(Load(kEntry), Status::kOk);
  ASSERT_EQ(Save(other), Status::kOk);
  EXPECT_EQ(Load(other), Status::kOk);
  EXPECT_EQ(Load(kEntry), Status::kOk);
  bytes[10] ^= 1U;
  EXPECT_EQ(Load(kEntry), Status::kOk);
}

TEST_F(PageIndexTest, CancellationAndCardErrorsNeverPublishPartialCounts) {
  auto entry = kEntry;
  entry.blocks = 1024;
  ASSERT_EQ(Save(entry), Status::kOk);
  count_.Reset();
  ASSERT_EQ(index_.Load(kPath, entry, count_), Status::kMore);
  ASSERT_EQ(index_.Step(), Status::kMore);
  ASSERT_EQ(index_.Step(), Status::kMore);
  index_.Cancel();
  EXPECT_FALSE(count_.Chapter());
  EXPECT_EQ(index_.Step(), Status::kInvalid);
  EXPECT_EQ(card_.OpenCount(), 0);
  card_.failReadAfter = 2;
  EXPECT_EQ(Load(entry), Status::kStoreFailed);
  EXPECT_EQ(index_.StoreStatus(), StorageStatus::kFailed);
  const auto writes = card_.written.size();
  card_.failReads = true;
  EXPECT_EQ(Save(kEntry), Status::kStoreFailed);
  EXPECT_EQ(card_.written.size(), writes);
  card_.failReads = false;
  card_.failWrites = StorageStatus::kNoSpace;
  EXPECT_EQ(Save(kEntry), Status::kStoreFailed);
  EXPECT_EQ(index_.StoreStatus(), StorageStatus::kNoSpace);
  card_.failWrites = StorageStatus::kOk;
  card_.failSyncs = true;
  EXPECT_EQ(Save(kEntry), Status::kStoreFailed);
  card_.failSyncs = false;
  EXPECT_EQ(Load(entry), Status::kOk);
}

TEST_F(PageIndexTest, RetryAfterFailedDirectorySyncMakesTheCountDurableWithoutAppendingAgain) {
  ASSERT_EQ(Save(kEntry), Status::kOk);
  auto other = kEntry;
  other.chapter++;
  Count(count_, other);
  auto status = index_.Save(kPath, other, count_);
  const auto before = card_.written.size();
  while (status == Status::kMore && card_.written.size() < before + 2) {
    status = index_.Step();
  }
  ASSERT_EQ(status, Status::kMore);
  card_.failSyncs = true;
  EXPECT_EQ(index_.Step(), Status::kStoreFailed);
  card_.failSyncs = false;
  ASSERT_EQ(Save(other), Status::kOk);
  EXPECT_EQ(card_.written.size(), before + 2);
  card_.PowerOff();
  card_.PowerOn();
  EXPECT_EQ(Load(other), Status::kOk);
  EXPECT_EQ(Load(kEntry), Status::kOk);
}

TEST_F(PageIndexTest, RejectsAStretchTooShortForTheMissingStarts) {
  auto entry = kEntry;
  entry.blocks = 5762;
  ASSERT_EQ(Save(entry), Status::kOk);
  auto& bytes = card_.entries.at(path_).data;
  core::StoreLe32(bytes, 1024 + 32, 7);
  Reseal(bytes, 1024);
  EXPECT_EQ(Load(entry), Status::kMiss);
}

TEST_F(PageIndexTest, PowerLossDuringReplacementPreservesTheNeighborAndEitherCompleteVersion) {
  ASSERT_EQ(Save(kEntry), Status::kOk);
  auto neighbor = kEntry;
  neighbor.chapter++;
  ASSERT_EQ(Save(neighbor), Status::kOk);
  auto replacement = kEntry;
  replacement.blocks = 250;
  replacement.key.chapter++;
  const auto saved = card_.entries.at(path_).data;
  for (const auto mode : {FakeStorage::Unsynced::kLost, FakeStorage::Unsynced::kKept, FakeStorage::Unsynced::kInPlace,
                          FakeStorage::Unsynced::kLastOnly}) {
    for (int stop = 0; stop <= 6; ++stop) {
      SCOPED_TRACE(stop);
      card_.Put(path_, saved);
      card_.changesUntilPowerOff = stop;
      card_.tornBytes = 37;
      card_.tornSpoilsSectors = true;
      card_.unsynced = mode;
      EXPECT_EQ(Save(replacement), stop == 6 ? Status::kOk : Status::kStoreFailed);
      card_.PowerOn();
      ASSERT_EQ(Load(neighbor), Status::kOk);
      const bool old = Load(kEntry) == Status::kOk;
      const bool updated = Load(replacement) == Status::kOk;
      EXPECT_NE(old, updated);
      if (stop == 6) {
        EXPECT_TRUE(updated);
      }
    }
  }
}

}  // namespace
}  // namespace bn::reader
