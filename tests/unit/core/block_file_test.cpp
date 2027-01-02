#include "core/block_file.h"

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "counters.h"
#include "storage_fakes.h"

namespace {

using bn::core::BlockFile;
using bn::core::OpenMode;
using bn::core::StorageStatus;
using bn::test::CounterNow;
using bn::test::FakeStorage;
using Bytes = FakeStorage::Bytes;

// Returns bytes whose values depend on their position in the file, which
// reveals a read from the wrong offset.
Bytes Numbered(std::size_t count, std::size_t from = 0) {
  Bytes bytes(count);
  for (std::size_t i = 0; i < count; ++i) {
    const std::size_t at = from + i;
    bytes[i] = static_cast<std::uint8_t>((at * 31) ^ (at >> 8U));
  }
  return bytes;
}

// A started storage with one file of 10,000 numbered bytes, and a BlockFile
// with a 4 KB buffer.
struct FileFixture {
  FileFixture() {
    storage.Put("/book", Numbered(10'000));
    EXPECT_EQ(storage.Start(), StorageStatus::kOk);
  }

  // Reads `count` bytes, and checks that they are those at offset `from` of the
  // file.
  void ExpectRead(std::size_t count, std::size_t from) {
    Bytes got(count);
    ASSERT_EQ(file.Read(got), static_cast<std::ptrdiff_t>(count)) << "at " << from;
    EXPECT_EQ(got, Numbered(count, from)) << "at " << from;
  }

  FakeStorage storage;
  std::array<std::uint8_t, 4096> buffer{};
  BlockFile file{buffer};
};

TEST(BlockFile, OpensAFileAndKnowsItsSize) {
  FileFixture fixture;
  EXPECT_FALSE(fixture.file.IsOpen());
  ASSERT_EQ(fixture.file.Open(fixture.storage, "/book", OpenMode::kRead), StorageStatus::kOk);
  EXPECT_TRUE(fixture.file.IsOpen());
  EXPECT_EQ(fixture.file.Size(), 10'000u);
  EXPECT_EQ(fixture.file.Position(), 0u);
  EXPECT_EQ(fixture.file.Remaining(), 10'000u);
  EXPECT_EQ(fixture.file.LastStatus(), StorageStatus::kOk);
  EXPECT_TRUE(fixture.storage.reads.empty()) << "opening reads nothing";

  fixture.file.Close();
  EXPECT_FALSE(fixture.file.IsOpen());
  EXPECT_EQ(fixture.file.Size(), 0u);
  EXPECT_EQ(fixture.storage.OpenCount(), 0);
}

TEST(BlockFile, ReportsWhyAFileCouldNotBeOpened) {
  FileFixture fixture;
  EXPECT_EQ(fixture.file.Open(fixture.storage, "/nothing", OpenMode::kRead), StorageStatus::kNotFound);
  EXPECT_FALSE(fixture.file.IsOpen());
  EXPECT_EQ(fixture.file.Open(fixture.storage, "book", OpenMode::kRead), StorageStatus::kBadPath);
  EXPECT_EQ(fixture.file.Open(fixture.storage, "/no/such/dir/file", OpenMode::kCreate), StorageStatus::kNotFound);

  FakeStorage absent;
  absent.present = false;
  EXPECT_EQ(absent.Start(), StorageStatus::kAbsent);
  EXPECT_EQ(fixture.file.Open(absent, "/book", OpenMode::kRead), StorageStatus::kAbsent);

  // Open() closes the file if it cannot get the file's size.
  fixture.storage.failSize = true;
  EXPECT_EQ(fixture.file.Open(fixture.storage, "/book", OpenMode::kRead), StorageStatus::kFailed);
  EXPECT_FALSE(fixture.file.IsOpen());
  EXPECT_EQ(fixture.storage.OpenCount(), 0);
}

TEST(BlockFile, ServesSmallReadsFromOneBlockAtATime) {
  FileFixture fixture;
  ASSERT_EQ(fixture.file.Open(fixture.storage, "/book", OpenMode::kRead), StorageStatus::kOk);
  for (std::size_t at = 0; at < 5'000; at += 100) {
    fixture.ExpectRead(100, at);
  }
  EXPECT_EQ(fixture.file.Position(), 5'000u);
  EXPECT_EQ(fixture.file.Remaining(), 5'000u);
  // Fifty calls read the card only twice, one block each time.
  ASSERT_EQ(fixture.storage.reads.size(), 2u);
  EXPECT_EQ(fixture.storage.reads[0].offset, 0u);
  EXPECT_EQ(fixture.storage.reads[0].size, 4096u);
  EXPECT_EQ(fixture.storage.reads[1].offset, 4096u);
  EXPECT_EQ(fixture.storage.reads[1].size, 4096u);
}

TEST(BlockFile, ShowsOnlyBufferedBytesWithoutMovingOrReadingStorage) {
  FileFixture f;
  ASSERT_EQ(f.file.Open(f.storage, "/book", OpenMode::kUpdate), StorageStatus::kOk);
  EXPECT_TRUE(f.file.BufferedAt(0).empty());
  ASSERT_TRUE(f.file.Seek(9000));
  f.ExpectRead(1, 9000);
  EXPECT_TRUE(f.file.BufferedAt(8191).empty());
  EXPECT_EQ(f.file.BufferedAt(8192).size(), 1808U);
  const auto tail = f.file.BufferedAt(9997);
  EXPECT_EQ(Bytes(tail.begin(), tail.end()), Numbered(3, 9997));
  EXPECT_TRUE(f.file.BufferedAt(10'000).empty());
  EXPECT_EQ(f.file.Position(), 9001U);
  EXPECT_EQ(f.storage.reads.size(), 1U);

  ASSERT_TRUE(f.file.Write(Numbered(1)));
  EXPECT_TRUE(f.file.BufferedAt(9000).empty());
  f.ExpectRead(1, 9002);
  EXPECT_FALSE(f.file.BufferedAt(9000).empty());
  f.file.Close();
  EXPECT_TRUE(f.file.BufferedAt(9000).empty());
}

TEST(BlockFile, RequestsBlocksAtMultiplesOfTheBlockSize) {
  FileFixture fixture;
  ASSERT_EQ(fixture.file.Open(fixture.storage, "/book", OpenMode::kRead), StorageStatus::kOk);
  ASSERT_TRUE(fixture.file.Seek(5'000));
  EXPECT_TRUE(fixture.storage.reads.empty()) << "seeking reads nothing";
  fixture.ExpectRead(10, 5'000);
  ASSERT_EQ(fixture.storage.reads.size(), 1u);
  EXPECT_EQ(fixture.storage.reads[0].offset, 4096u);
  EXPECT_EQ(fixture.storage.reads[0].size, 4096u);

  // The last block ends with the file.
  ASSERT_TRUE(fixture.file.Seek(9'000));
  Bytes rest(2'000);
  EXPECT_EQ(fixture.file.Read(rest), 1'000);
  rest.resize(1'000);
  EXPECT_EQ(rest, Numbered(1'000, 9'000));
  ASSERT_EQ(fixture.storage.reads.size(), 2u);
  EXPECT_EQ(fixture.storage.reads[1].offset, 8192u);
  EXPECT_EQ(fixture.storage.reads[1].size, 1808u);

  EXPECT_EQ(fixture.file.Read(rest), 0);
  EXPECT_EQ(fixture.file.Remaining(), 0u);
  EXPECT_EQ(fixture.storage.reads.size(), 2u);
  EXPECT_EQ(fixture.file.LastStatus(), StorageStatus::kOk);
}

TEST(BlockFile, SeeksInsideTheBufferWithoutReadingStorage) {
  FileFixture fixture;
  ASSERT_EQ(fixture.file.Open(fixture.storage, "/book", OpenMode::kRead), StorageStatus::kOk);
  fixture.ExpectRead(10, 0);
  ASSERT_TRUE(fixture.file.Seek(2'000));
  fixture.ExpectRead(10, 2'000);
  ASSERT_TRUE(fixture.file.Seek(5));
  fixture.ExpectRead(5, 5);
  ASSERT_TRUE(fixture.file.Seek(4'090));
  fixture.ExpectRead(6, 4'090);
  EXPECT_EQ(fixture.storage.reads.size(), 1u);

  EXPECT_TRUE(fixture.file.Seek(10'000)) << "seeking to the end succeeds";
  EXPECT_FALSE(fixture.file.Seek(10'001));
  EXPECT_EQ(fixture.file.Position(), 10'000u);
}

TEST(BlockFile, ReadsWholeBlocksOfALongReadStraightToTheCaller) {
  FileFixture fixture;
  ASSERT_EQ(fixture.file.Open(fixture.storage, "/book", OpenMode::kRead), StorageStatus::kOk);
  fixture.ExpectRead(10'000, 0);
  // BlockFile reads two whole blocks in one call, and the rest through the
  // buffer.
  ASSERT_EQ(fixture.storage.reads.size(), 2u);
  EXPECT_EQ(fixture.storage.reads[0].offset, 0u);
  EXPECT_EQ(fixture.storage.reads[0].size, 8192u);
  EXPECT_EQ(fixture.storage.reads[1].offset, 8192u);
  EXPECT_EQ(fixture.storage.reads[1].size, 1808u);

  // For a read that starts inside a block, BlockFile uses the buffer up to the
  // next block. It then reads whole blocks directly into the caller's memory,
  // and uses the buffer again for the rest.
  fixture.storage.reads.clear();
  ASSERT_TRUE(fixture.file.Seek(100));
  fixture.ExpectRead(8'192, 100);
  ASSERT_EQ(fixture.storage.reads.size(), 3u);
  EXPECT_EQ(fixture.storage.reads[0].offset, 0u);
  EXPECT_EQ(fixture.storage.reads[0].size, 4096u);
  EXPECT_EQ(fixture.storage.reads[1].offset, 4096u);
  EXPECT_EQ(fixture.storage.reads[1].size, 4096u);
  EXPECT_EQ(fixture.storage.reads[2].offset, 8192u);
  EXPECT_EQ(fixture.storage.reads[2].size, 1808u);
}

TEST(BlockFile, CountsReadsOfTheCardTheirBytesAndTheJumpsBetweenThem) {
  FileFixture fixture;
  ASSERT_EQ(fixture.file.Open(fixture.storage, "/book", OpenMode::kRead), StorageStatus::kOk);
  const std::uint32_t reads = CounterNow("sd_reads");
  const std::uint32_t bytes = CounterNow("sd_read_bytes");
  const std::uint32_t seeks = CounterNow("sd_seeks");

  // A read from start to end needs three blocks, each of which starts where the
  // previous one ended.
  for (std::size_t at = 0; at < 10'000; at += 100) {
    fixture.ExpectRead(100, at);
  }
  EXPECT_EQ(CounterNow("sd_reads"), reads + 3);
  EXPECT_EQ(CounterNow("sd_read_bytes"), bytes + 10'000);
  EXPECT_EQ(CounterNow("sd_seeks"), seeks);

  // A read counts as a seek if it goes back to the start or skips a block.
  ASSERT_TRUE(fixture.file.Seek(0));
  fixture.ExpectRead(1, 0);
  EXPECT_EQ(CounterNow("sd_seeks"), seeks + 1);
  ASSERT_TRUE(fixture.file.Seek(8'192));
  fixture.ExpectRead(1, 8'192);
  EXPECT_EQ(CounterNow("sd_seeks"), seeks + 2);
  EXPECT_EQ(CounterNow("sd_reads"), reads + 5);

  // Each BlockFile tracks its own position.
  std::array<std::uint8_t, 512> otherBuffer{};
  BlockFile other(otherBuffer);
  ASSERT_EQ(other.Open(fixture.storage, "/book", OpenMode::kRead), StorageStatus::kOk);
  std::array<std::uint8_t, 4> few{};
  ASSERT_EQ(other.Read(few), 4);
  EXPECT_EQ(CounterNow("sd_seeks"), seeks + 2) << "a read at the start of a newly opened file is not a seek";
}

TEST(BlockFile, ReadsExactlyOrNotAtAll) {
  FileFixture fixture;
  ASSERT_EQ(fixture.file.Open(fixture.storage, "/book", OpenMode::kRead), StorageStatus::kOk);
  Bytes ten(10);
  ASSERT_TRUE(fixture.file.ReadAt(9'990, ten));
  EXPECT_EQ(ten, Numbered(10, 9'990));
  EXPECT_EQ(fixture.file.Position(), 10'000u);

  EXPECT_FALSE(fixture.file.ReadAt(9'995, ten)) << "the file ends first";
  EXPECT_EQ(fixture.file.LastStatus(), StorageStatus::kFailed);
  EXPECT_FALSE(fixture.file.ReadAt(20'000, ten)) << "past the end";

  ASSERT_TRUE(fixture.file.Seek(0));
  ASSERT_TRUE(fixture.file.ReadExactly(ten));
  EXPECT_EQ(ten, Numbered(10, 0));
  EXPECT_TRUE(fixture.file.ReadExactly({})) << "an empty read always succeeds";
}

TEST(BlockFile, ReportsAReadThatFailed) {
  FileFixture fixture;
  ASSERT_EQ(fixture.file.Open(fixture.storage, "/book", OpenMode::kRead), StorageStatus::kOk);
  fixture.storage.failReads = true;
  Bytes some(10);
  EXPECT_EQ(fixture.file.Read(some), bn::core::ByteSource::kError);
  EXPECT_EQ(fixture.file.LastStatus(), StorageStatus::kFailed);
  EXPECT_FALSE(fixture.file.ReadExactly(some));
  Bytes many(8'192);
  EXPECT_EQ(fixture.file.Read(many), bn::core::ByteSource::kError) << "a read straight to the caller fails too";

  // The open file works again as soon as the card does.
  fixture.storage.failReads = false;
  fixture.ExpectRead(10, 0);
  EXPECT_TRUE(fixture.file.Failed());
  ASSERT_EQ(fixture.file.Reopen(fixture.storage, "/book"), StorageStatus::kOk);
  EXPECT_FALSE(fixture.file.Failed());
  fixture.ExpectRead(10, 0);
  fixture.ExpectRead(6'000, 10);
}

TEST(BlockFile, HasNotFailedWhereTheFileEndsBeforeTheCallerExpectedOrTheCallerMayNotWrite) {
  FileFixture fixture;
  ASSERT_EQ(fixture.file.Open(fixture.storage, "/book", OpenMode::kRead), StorageStatus::kOk);
  Bytes ten(10);
  EXPECT_FALSE(fixture.file.ReadAt(9'995, ten));
  EXPECT_FALSE(fixture.file.ReadAt(20'000, ten));
  EXPECT_FALSE(fixture.file.Write(ten));
  EXPECT_FALSE(fixture.file.Failed());
}

TEST(BlockFile, KeepsWhatAFileThatItCreatedHoldsWhenItOpensTheFileAgain) {
  FileFixture fixture;
  ASSERT_EQ(fixture.file.Open(fixture.storage, "/new", OpenMode::kCreate), StorageStatus::kOk);
  ASSERT_TRUE(fixture.file.Write(Numbered(100)));
  ASSERT_TRUE(fixture.file.Sync());
  fixture.storage.failWriteAfter = 0;
  EXPECT_FALSE(fixture.file.Write(Numbered(50, 100)));
  EXPECT_TRUE(fixture.file.Failed());
  ASSERT_EQ(fixture.file.Reopen(fixture.storage, "/new"), StorageStatus::kOk);
  EXPECT_EQ(fixture.file.Size(), 100U);
  EXPECT_EQ(fixture.file.Position(), 0U);
  // The caller writes the lost data again.
  ASSERT_TRUE(fixture.file.Seek(100));
  ASSERT_TRUE(fixture.file.Write(Numbered(50, 100)));
  EXPECT_TRUE(fixture.file.Sync());
  EXPECT_EQ(fixture.storage.Contents("/new"), Numbered(150));
  EXPECT_EQ(fixture.storage.OpenCount(), 1);
}

TEST(BlockFile, StaysFailedAndCanTryAgainWhereTheCardDoesNotOpenTheFile) {
  FileFixture fixture;
  ASSERT_EQ(fixture.file.Open(fixture.storage, "/book", OpenMode::kRead), StorageStatus::kOk);
  Bytes some(10);
  fixture.storage.failReadAfter = 0;
  EXPECT_FALSE(fixture.file.ReadAt(0, some));
  fixture.storage.failSize = true;
  EXPECT_EQ(fixture.file.Reopen(fixture.storage, "/book"), StorageStatus::kFailed);
  EXPECT_FALSE(fixture.file.IsOpen());
  EXPECT_TRUE(fixture.file.Failed());
  EXPECT_FALSE(fixture.file.ReadAt(0, some));
  EXPECT_EQ(fixture.storage.OpenCount(), 0);
  fixture.storage.failSize = false;
  ASSERT_EQ(fixture.file.Reopen(fixture.storage, "/book"), StorageStatus::kOk);
  EXPECT_FALSE(fixture.file.Failed());
  EXPECT_FALSE(fixture.file.Write(some)) << "it is open for reading, as before";
  fixture.ExpectRead(10, 0);
}

TEST(BlockFile, CountsTheReadsThatStorageFailedAndNoOthers) {
  FileFixture fixture;
  ASSERT_EQ(fixture.file.Open(fixture.storage, "/book", OpenMode::kRead), StorageStatus::kOk);
  Bytes ten(10);
  // A file that is shorter than the caller expected does not count as a failed
  // read.
  EXPECT_FALSE(fixture.file.ReadAt(9'995, ten));
  EXPECT_FALSE(fixture.file.ReadAt(20'000, ten));
  EXPECT_EQ(fixture.file.LastStatus(), StorageStatus::kFailed);
  EXPECT_EQ(fixture.file.FailedReads(), 0U);

  fixture.storage.failReads = true;
  EXPECT_FALSE(fixture.file.ReadAt(0, ten));
  EXPECT_EQ(fixture.file.FailedReads(), 1U);
  Bytes many(8'192);
  EXPECT_FALSE(fixture.file.ReadAt(0, many)) << "straight to the caller";
  EXPECT_EQ(fixture.file.FailedReads(), 2U);

  // Reopen() and a successful read keep the count. Open() resets it.
  fixture.storage.failReads = false;
  ASSERT_EQ(fixture.file.Reopen(fixture.storage, "/book"), StorageStatus::kOk);
  EXPECT_TRUE(fixture.file.ReadAt(0, ten));
  EXPECT_EQ(fixture.file.FailedReads(), 2U);
  ASSERT_EQ(fixture.file.Open(fixture.storage, "/book", OpenMode::kRead), StorageStatus::kOk);
  EXPECT_EQ(fixture.file.FailedReads(), 0U);
}

TEST(BlockFile, ReadsShortFromAFileThatHasShrunkSinceItWasOpened) {
  FileFixture fixture;
  ASSERT_EQ(fixture.file.Open(fixture.storage, "/book", OpenMode::kRead), StorageStatus::kOk);
  fixture.storage.entries.at("/book").data.resize(6'000);
  Bytes all(10'000);
  EXPECT_EQ(fixture.file.Read(all), 6'000);
  all.resize(6'000);
  EXPECT_EQ(all, Numbered(6'000));
  EXPECT_FALSE(fixture.file.ReadExactly(std::span(all).first(10)));
}

TEST(BlockFile, WritesAtThePositionAndReadsBack) {
  FileFixture fixture;
  ASSERT_EQ(fixture.file.Open(fixture.storage, "/new", OpenMode::kCreate), StorageStatus::kOk);
  EXPECT_EQ(fixture.file.Size(), 0u);
  const std::uint32_t writes = CounterNow("sd_writes");
  const std::uint32_t bytes = CounterNow("sd_write_bytes");
  const std::uint32_t seeks = CounterNow("sd_seeks");

  ASSERT_TRUE(fixture.file.Write(Numbered(100)));
  ASSERT_TRUE(fixture.file.Write(Numbered(5'000, 100)));
  EXPECT_TRUE(fixture.file.Write({})) << "an empty write succeeds";
  EXPECT_EQ(fixture.file.Size(), 5'100u);
  EXPECT_EQ(fixture.file.Position(), 5'100u);
  EXPECT_EQ(fixture.storage.writes, 2) << "one write to storage for each call, however long";
  EXPECT_EQ(CounterNow("sd_writes"), writes + 2);
  EXPECT_EQ(CounterNow("sd_write_bytes"), bytes + 5'100);
  EXPECT_EQ(CounterNow("sd_seeks"), seeks);

  // Overwriting existing bytes requires a seek back.
  ASSERT_TRUE(fixture.file.Seek(50));
  ASSERT_TRUE(fixture.file.Write(Bytes(10, 0xEE)));
  EXPECT_EQ(fixture.file.Size(), 5'100u);
  EXPECT_EQ(fixture.file.Position(), 60u);
  EXPECT_EQ(CounterNow("sd_seeks"), seeks + 1);

  Bytes expected = Numbered(5'100);
  std::fill_n(expected.begin() + 50, 10, std::uint8_t{0xEE});
  EXPECT_EQ(fixture.storage.Contents("/new"), expected);
  ASSERT_TRUE(fixture.file.Seek(0));
  Bytes got(5'100);
  ASSERT_EQ(fixture.file.Read(got), 5'100);
  EXPECT_EQ(got, expected);
}

TEST(BlockFile, ReadsBackAWriteEvenWhenTheBufferHeldTheOldBytes) {
  FileFixture fixture;
  ASSERT_EQ(fixture.file.Open(fixture.storage, "/new", OpenMode::kCreate), StorageStatus::kOk);
  ASSERT_TRUE(fixture.file.Write(Numbered(8'192)));
  ASSERT_TRUE(fixture.file.Seek(0));
  fixture.ExpectRead(10, 0);  // The first block is now in the buffer.
  ASSERT_TRUE(fixture.file.Seek(4));
  ASSERT_TRUE(fixture.file.Write(Bytes(2, 0xEE)));
  ASSERT_TRUE(fixture.file.Seek(0));
  Bytes got(8);
  ASSERT_EQ(fixture.file.Read(got), 8);
  Bytes expected = Numbered(8);
  expected[4] = 0xEE;
  expected[5] = 0xEE;
  EXPECT_EQ(got, expected);
}

TEST(BlockFile, KeepsItsBufferedBlockThroughAWriteElsewhereInTheFile) {
  FileFixture fixture;
  ASSERT_EQ(fixture.file.Open(fixture.storage, "/new", OpenMode::kCreate), StorageStatus::kOk);
  ASSERT_TRUE(fixture.file.Write(Numbered(12'288)));
  ASSERT_TRUE(fixture.file.Seek(4'096));
  fixture.ExpectRead(10, 4'096);  // The second block is now in the buffer.
  ASSERT_EQ(fixture.storage.reads.size(), 1u);

  // These writes do not change the buffered block: they are before it, directly
  // before it, directly after it, and at the end of the file.
  for (const std::uint32_t at :
       {std::uint32_t{100}, std::uint32_t{4'090}, std::uint32_t{8'192}, std::uint32_t{12'288}}) {
    ASSERT_TRUE(fixture.file.Seek(at));
    ASSERT_TRUE(fixture.file.Write(Bytes(6, 0xEE)));
  }
  Bytes block(4'096);
  ASSERT_TRUE(fixture.file.ReadAt(4'096, block));
  EXPECT_EQ(block, Numbered(4'096, 4'096));
  EXPECT_EQ(fixture.storage.reads.size(), 1u) << "the block came from the buffer";

  // Each of these writes changes one byte of the buffered block, the last or
  // the first.
  for (const std::uint32_t at : {std::uint32_t{8'191}, std::uint32_t{4'095}}) {
    ASSERT_TRUE(fixture.file.Seek(at));
    ASSERT_TRUE(fixture.file.Write(Bytes(2, 0xDD)));
    const std::size_t before = fixture.storage.reads.size();
    Bytes few(10);
    ASSERT_TRUE(fixture.file.ReadAt(4'096, few));
    const Bytes& now = fixture.storage.Contents("/new");
    EXPECT_EQ(few, Bytes(now.begin() + 4'096, now.begin() + 4'106)) << at;
    EXPECT_EQ(fixture.storage.reads.size(), before + 1) << at;
    ASSERT_TRUE(fixture.file.ReadAt(8'182, few));
    EXPECT_EQ(few, Bytes(now.begin() + 8'182, now.begin() + 8'192)) << at;
    EXPECT_EQ(fixture.storage.reads.size(), before + 1) << at;
  }
}

TEST(BlockFile, RejectsWritesToAFileOpenedForReading) {
  FileFixture fixture;
  ASSERT_EQ(fixture.file.Open(fixture.storage, "/book", OpenMode::kRead), StorageStatus::kOk);
  EXPECT_FALSE(fixture.file.Write(Numbered(10)));
  EXPECT_EQ(fixture.file.LastStatus(), StorageStatus::kFailed);
  EXPECT_EQ(fixture.storage.writes, 0);
  EXPECT_EQ(fixture.storage.Contents("/book"), Numbered(10'000));
}

TEST(BlockFile, ReportsAWriteOrASyncThatFailed) {
  FileFixture fixture;
  ASSERT_EQ(fixture.file.Open(fixture.storage, "/new", OpenMode::kCreate), StorageStatus::kOk);
  fixture.storage.failWrites = StorageStatus::kNoSpace;
  EXPECT_FALSE(fixture.file.Write(Numbered(10)));
  EXPECT_EQ(fixture.file.LastStatus(), StorageStatus::kNoSpace);
  EXPECT_EQ(fixture.file.Size(), 0u);
  EXPECT_EQ(fixture.file.Position(), 0u);
  EXPECT_TRUE(fixture.file.Failed());

  fixture.storage.failWrites = StorageStatus::kOk;
  ASSERT_EQ(fixture.file.Reopen(fixture.storage, "/new"), StorageStatus::kOk);
  ASSERT_TRUE(fixture.file.Write(Numbered(10)));
  const std::uint32_t syncs = CounterNow("sd_syncs");
  EXPECT_TRUE(fixture.file.Sync());
  EXPECT_EQ(fixture.storage.syncs, 1);
  EXPECT_EQ(CounterNow("sd_syncs"), syncs + 1);
  fixture.storage.failSyncs = true;
  EXPECT_FALSE(fixture.file.Sync());
  EXPECT_EQ(fixture.file.LastStatus(), StorageStatus::kFailed);
  EXPECT_TRUE(fixture.file.Failed());
}

TEST(BlockFile, GoesOnAfterARejectedWriteToAnotherFileUnlessItHasSomethingUnsynced) {
  FileFixture fixture;
  ASSERT_EQ(fixture.file.Open(fixture.storage, "/book", OpenMode::kRead), StorageStatus::kOk);
  fixture.ExpectRead(10, 0);
  std::array<std::array<std::uint8_t, 4096>, 4> buffers{};
  BlockFile rejected{buffers[0]};
  BlockFile created{buffers[1]};
  BlockFile written{buffers[2]};
  BlockFile synced{buffers[3]};
  ASSERT_EQ(rejected.Open(fixture.storage, "/new", OpenMode::kCreate), StorageStatus::kOk);
  ASSERT_EQ(created.Open(fixture.storage, "/created", OpenMode::kCreate), StorageStatus::kOk);
  ASSERT_EQ(written.Open(fixture.storage, "/written", OpenMode::kCreate), StorageStatus::kOk);
  ASSERT_EQ(synced.Open(fixture.storage, "/synced", OpenMode::kCreate), StorageStatus::kOk);
  ASSERT_TRUE(written.Sync() && written.Write(Numbered(10)));
  ASSERT_TRUE(synced.Write(Numbered(10)) && synced.Sync());

  fixture.storage.failWriteAfter = 0;
  EXPECT_FALSE(rejected.Write(Numbered(10)));
  const int opens = fixture.storage.opens;
  fixture.ExpectRead(6'000, 10);
  EXPECT_TRUE(synced.Write(Numbered(10)));
  EXPECT_TRUE(synced.Sync());
  EXPECT_EQ(synced.Size(), 20U);
  EXPECT_EQ(fixture.storage.opens, opens);
  EXPECT_FALSE(fixture.file.Failed() || synced.Failed());
  // Each file that may have lost data reports this at its own next call.
  for (BlockFile* file : {&rejected, &created, &written}) {
    EXPECT_FALSE(file->Write(Numbered(10)));
    EXPECT_TRUE(file->Failed());
  }
  EXPECT_FALSE(written.Sync());
}

TEST(BlockFile, ClosesItsFileWhenDestroyedOrReopened) {
  FileFixture fixture;
  {
    std::array<std::uint8_t, 64> buffer{};
    BlockFile scoped(buffer);
    ASSERT_EQ(scoped.Open(fixture.storage, "/book", OpenMode::kRead), StorageStatus::kOk);
    EXPECT_EQ(fixture.storage.OpenCount(), 1);
  }
  EXPECT_EQ(fixture.storage.OpenCount(), 0);

  // Opening another file closes the previous one.
  fixture.storage.Put("/other", Numbered(3));
  ASSERT_EQ(fixture.file.Open(fixture.storage, "/book", OpenMode::kRead), StorageStatus::kOk);
  ASSERT_EQ(fixture.file.Open(fixture.storage, "/other", OpenMode::kRead), StorageStatus::kOk);
  EXPECT_EQ(fixture.storage.OpenCount(), 1);
  EXPECT_EQ(fixture.file.Size(), 3u);
  // A failed attempt to open another file also closes the previous one.
  EXPECT_EQ(fixture.file.Open(fixture.storage, "/nothing", OpenMode::kRead), StorageStatus::kNotFound);
  EXPECT_EQ(fixture.storage.OpenCount(), 0);
}

TEST(BlockFile, DoesNothingWhileClosed) {
  FileFixture fixture;
  Bytes some(10);
  EXPECT_EQ(fixture.file.Read(some), bn::core::ByteSource::kError);
  EXPECT_FALSE(fixture.file.ReadExactly(some));
  EXPECT_FALSE(fixture.file.ReadAt(0, some));
  EXPECT_FALSE(fixture.file.Write(some));
  EXPECT_FALSE(fixture.file.Sync());
  fixture.file.Close();
  EXPECT_EQ(fixture.storage.closes, 0);
}

TEST(BlockFile, OpensOnlyAsManyFilesAsTheStorageAllows) {
  FileFixture fixture;
  ASSERT_EQ(bn::core::Storage::kMaxOpen, 8u);
  std::array<std::array<std::uint8_t, 16>, bn::core::Storage::kMaxOpen + 1> buffers{};
  std::vector<std::unique_ptr<BlockFile>> files;
  files.reserve(buffers.size());
  for (std::array<std::uint8_t, 16>& buffer : buffers) {
    files.push_back(std::make_unique<BlockFile>(buffer));
  }
  for (std::size_t i = 0; i < bn::core::Storage::kMaxOpen; ++i) {
    ASSERT_EQ(files[i]->Open(fixture.storage, "/book", OpenMode::kRead), StorageStatus::kOk) << i;
  }
  EXPECT_EQ(files.back()->Open(fixture.storage, "/book", OpenMode::kRead), StorageStatus::kTooManyOpen);
  files.front()->Close();
  EXPECT_EQ(files.back()->Open(fixture.storage, "/book", OpenMode::kRead), StorageStatus::kOk);
}

TEST(BlockFile, OpensAnExistingFileForUpdateAndKeepsItsContents) {
  FileFixture fixture;
  ASSERT_EQ(fixture.file.Open(fixture.storage, "/book", OpenMode::kUpdate), StorageStatus::kOk);
  EXPECT_EQ(fixture.file.Size(), 10'000u);
  EXPECT_EQ(fixture.file.Position(), 0u);
  fixture.ExpectRead(100, 0);

  // Write over existing bytes, and then past the end.
  ASSERT_TRUE(fixture.file.Seek(4'000));
  ASSERT_TRUE(fixture.file.Write(Bytes(10, 0xEE)));
  EXPECT_EQ(fixture.file.Size(), 10'000u);
  ASSERT_TRUE(fixture.file.Seek(10'000));
  ASSERT_TRUE(fixture.file.Write(Numbered(500, 10'000)));
  EXPECT_EQ(fixture.file.Size(), 10'500u);

  Bytes expected = Numbered(10'500);
  std::fill_n(expected.begin() + 4'000, 10, std::uint8_t{0xEE});
  EXPECT_EQ(fixture.storage.Contents("/book"), expected);
  ASSERT_TRUE(fixture.file.Seek(0));
  Bytes got(10'500);
  ASSERT_EQ(fixture.file.Read(got), 10'500);
  EXPECT_EQ(got, expected);
}

TEST(BlockFile, DoesNotCreateAMissingFileOpenedForUpdate) {
  FileFixture fixture;
  EXPECT_EQ(fixture.file.Open(fixture.storage, "/none", OpenMode::kUpdate), StorageStatus::kNotFound);
  EXPECT_FALSE(fixture.file.IsOpen());
  EXPECT_FALSE(fixture.storage.Has("/none"));
  EXPECT_EQ(fixture.storage.changes, 0) << "and it makes no change that a power loss could interrupt";
}

TEST(BlockFile, KeepsOnlySyncedWritesToAFileOpenedForUpdateAcrossAPowerLoss) {
  FileFixture fixture;
  ASSERT_EQ(fixture.file.Open(fixture.storage, "/book", OpenMode::kUpdate), StorageStatus::kOk);
  ASSERT_TRUE(fixture.file.Seek(10'000));
  ASSERT_TRUE(fixture.file.Write(Numbered(100, 10'000)));
  ASSERT_TRUE(fixture.file.Sync());
  ASSERT_TRUE(fixture.file.Write(Numbered(100, 10'100)));
  fixture.storage.PowerOff();
  fixture.storage.PowerOn();
  ASSERT_EQ(fixture.storage.Start(), StorageStatus::kOk);
  EXPECT_EQ(fixture.storage.Contents("/book"), Numbered(10'100)) << "the original contents and the synced write only";
}

TEST(BlockFile, AllowsOneWriterOrAnyNumberOfReadersOfAFile) {
  FileFixture fixture;
  std::array<std::uint8_t, 16> otherBuffer{};
  BlockFile other(otherBuffer);

  // While one BlockFile has the file open for reading, another can open it for
  // reading, but not for writing.
  ASSERT_EQ(fixture.file.Open(fixture.storage, "/book", OpenMode::kRead), StorageStatus::kOk);
  EXPECT_EQ(other.Open(fixture.storage, "/book", OpenMode::kRead), StorageStatus::kOk);
  other.Close();
  EXPECT_EQ(other.Open(fixture.storage, "/book", OpenMode::kUpdate), StorageStatus::kFailed);
  EXPECT_EQ(other.Open(fixture.storage, "/book", OpenMode::kCreate), StorageStatus::kFailed);
  EXPECT_EQ(fixture.storage.Contents("/book"), Numbered(10'000)) << "and it was not emptied";
  fixture.file.Close();

  // While one BlockFile has the file open for writing, in either mode, another
  // cannot open it at all.
  for (const OpenMode writing : {OpenMode::kUpdate, OpenMode::kCreate}) {
    ASSERT_EQ(fixture.file.Open(fixture.storage, "/book", writing), StorageStatus::kOk);
    for (const OpenMode mode : {OpenMode::kRead, OpenMode::kUpdate, OpenMode::kCreate}) {
      EXPECT_EQ(other.Open(fixture.storage, "/book", mode), StorageStatus::kFailed);
    }
    fixture.file.Close();
  }
  EXPECT_EQ(other.Open(fixture.storage, "/book", OpenMode::kRead), StorageStatus::kOk) << "once it is closed";
}

TEST(BlockFile, WorksWithABufferOfAnySizeOrNone) {
  FakeStorage storage;
  storage.Put("/book", Numbered(1'000));
  ASSERT_EQ(storage.Start(), StorageStatus::kOk);

  // The blocks are seven bytes long, and start at multiples of seven.
  std::array<std::uint8_t, 7> small{};
  BlockFile file(small);
  ASSERT_EQ(file.Open(storage, "/book", OpenMode::kRead), StorageStatus::kOk);
  Bytes got(1'000);
  std::size_t at = 0;
  for (const std::size_t piece : {1u, 2u, 3u, 5u, 8u, 13u, 21u, 34u, 55u, 89u, 144u, 233u, 392u}) {
    ASSERT_EQ(file.Read(std::span(got).subspan(at, piece)), static_cast<std::ptrdiff_t>(piece));
    at += piece;
  }
  ASSERT_EQ(at, 1'000u);
  EXPECT_EQ(got, Numbered(1'000));
  for (const FakeStorage::ReadCall& call : storage.reads) {
    EXPECT_EQ(call.offset % 7, 0u);
  }

  // Without a buffer, every read goes directly to storage.
  storage.reads.clear();
  BlockFile bare({});
  ASSERT_EQ(bare.Open(storage, "/book", OpenMode::kRead), StorageStatus::kOk);
  ASSERT_TRUE(bare.Seek(3));
  Bytes five(5);
  ASSERT_EQ(bare.Read(five), 5);
  EXPECT_EQ(five, Numbered(5, 3));
  ASSERT_EQ(storage.reads.size(), 1u);
  EXPECT_EQ(storage.reads[0].offset, 3u);
  EXPECT_EQ(storage.reads[0].size, 5u);
}

// Reads a source to its end, as a parser does.
Bytes Drain(bn::core::ByteSource& source) {
  Bytes all;
  std::array<std::uint8_t, 300> piece{};
  for (;;) {
    const std::ptrdiff_t read = source.Read(piece);
    if (read <= 0) {
      break;
    }
    all.insert(all.end(), piece.begin(), piece.begin() + read);
  }
  return all;
}

TEST(BlockFile, IsAByteSource) {
  FileFixture fixture;
  ASSERT_EQ(fixture.file.Open(fixture.storage, "/book", OpenMode::kRead), StorageStatus::kOk);
  EXPECT_EQ(Drain(fixture.file), Numbered(10'000));
}

}  // namespace
