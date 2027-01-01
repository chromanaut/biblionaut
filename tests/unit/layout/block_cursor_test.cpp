#include "layout/block_cursor.h"

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <string>

#include "bundle_builder.h"
#include "core/block_file.h"
#include "core/storage.h"
#include "epub/bundle.h"
#include "epub/segment.h"
#include "layout/known_blocks.h"
#include "storage_fakes.h"

namespace {

using bn::epub::SegmentStatus;
using bn::layout::BlockCursor;
using bn::layout::KnownBlocks;
using Going = BlockCursor::Going;

// A chapter of `blocks` empty paragraphs, open in a segment reader. In the test's
// bundles, the blocks begin 100 bytes apart in the source, starting at 100.
struct Fixture {
  explicit Fixture(std::size_t blocks) {
    EXPECT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
    bn::test::BookChapter chapter;
    chapter.blocks.assign(blocks, bn::test::BookParagraph(""));
    EXPECT_TRUE(bn::test::WriteBundle(storage, "/book.bundle", {chapter}));
    EXPECT_EQ(file.Open(storage, "/book.bundle", bn::core::OpenMode::kRead), bn::core::StorageStatus::kOk);
    EXPECT_EQ(bundle.Open(file), bn::epub::BundleStatus::kOk);
    const std::expected<bn::epub::BundleChapter, bn::epub::BundleStatus> record = bundle.ReadChapter(0);
    if (!record) {
      ADD_FAILURE() << "the bundle has no chapter";
      return;
    }
    EXPECT_EQ(reader.BeginOpen(file, *record), SegmentStatus::kOk);
    while (reader.Step()) {
    }
    EXPECT_EQ(reader.Status(), SegmentStatus::kOk);
  }

  // Moves to `block`, in as many steps as it takes.
  static Going Go(BlockCursor& cursor, std::uint32_t block) {
    Going going = cursor.GoTo(block);
    for (int steps = 0; going == Going::kOnTheWay && steps < 1000; ++steps) {
      going = cursor.Step();
    }
    return going;
  }
  // Reads the head of the block at the reader's position, and returns the
  // block's number.
  std::optional<std::uint32_t> ReadHead(BlockCursor& cursor) {
    bn::epub::SegmentBlock head;
    SegmentStatus status = SegmentStatus::kMore;
    while (status == SegmentStatus::kMore) {
      status = reader.ReadBlock(head);
    }
    if (status != SegmentStatus::kOk) {
      return std::nullopt;
    }
    cursor.HeadRead(head);
    return head.index;
  }
  // Reads the rest of the block whose head has been read.
  void ReadItems(BlockCursor& cursor, std::uint32_t block) {
    bn::epub::SegmentItem item;
    SegmentStatus status = SegmentStatus::kMore;
    do {
      status = reader.NextItem(item);
    } while (status == SegmentStatus::kMore || (status == SegmentStatus::kOk && item.kind != bn::epub::ItemKind::kEnd));
    ASSERT_EQ(status, SegmentStatus::kOk);
    cursor.Ended(block);
  }

  bn::test::FakeStorage storage;
  alignas(4) std::array<std::uint8_t, 4096> fileBuffer{};
  bn::core::BlockFile file{fileBuffer};
  alignas(4) std::array<std::uint8_t, bn::epub::kBundlePageBytes> bundlePage{};
  bn::epub::Bundle bundle{bundlePage};
  alignas(4) std::array<std::uint8_t, bn::epub::kBundlePageBytes> readerPage{};
  bn::epub::SegmentReader reader{readerPage};
};

TEST(BlockCursor, FindsABlockInTheIndexAndIsAtTheNextOnceTheBlockIsRead) {
  Fixture f(100);
  BlockCursor cursor(f.reader);
  EXPECT_FALSE(cursor.Source().has_value());
  ASSERT_EQ(f.Go(cursor, 5), Going::kThere);
  EXPECT_EQ(cursor.Source(), 600U);
  EXPECT_EQ(f.ReadHead(cursor), 5U);
  f.ReadItems(cursor, 5);
  EXPECT_EQ(cursor.GoTo(6), Going::kThere);
  EXPECT_EQ(f.ReadHead(cursor), 6U);
  EXPECT_EQ(cursor.BlocksFound(), 1U);

  // The reader is past the head of block 6, so the cursor must look up the
  // block again.
  ASSERT_EQ(f.Go(cursor, 6), Going::kThere);
  EXPECT_EQ(f.ReadHead(cursor), 6U);
  EXPECT_EQ(cursor.BlocksFound(), 2U);
  f.ReadItems(cursor, 6);
  cursor.Lost();
  ASSERT_EQ(f.Go(cursor, 7), Going::kThere);
  EXPECT_EQ(cursor.BlocksFound(), 3U);
  EXPECT_EQ(cursor.Source(), 800U);
}

TEST(BlockCursor, GoesToAKnownBlockWithoutTheIndex) {
  Fixture f(200);
  KnownBlocks known;
  BlockCursor cursor(f.reader, &known);
  ASSERT_EQ(f.Go(cursor, 100), Going::kThere);
  // The lookup also gave the cursor the locations of the next block and of the
  // previous blocks.
  for (const std::uint32_t block : {101U, 100U, 60U, 38U}) {
    EXPECT_EQ(cursor.GoTo(block), Going::kThere) << block;
    EXPECT_EQ(f.ReadHead(cursor), block);
  }
  EXPECT_EQ(cursor.BlocksFound(), 1U);
  EXPECT_EQ(cursor.BlocksKnown(), 4U);
  // Reading a block's head also gives the cursor the block's location.
  f.ReadItems(cursor, 38);
  known.Forget();
  ASSERT_EQ(cursor.GoTo(39), Going::kThere);
  EXPECT_EQ(f.ReadHead(cursor), 39U);
  EXPECT_EQ(cursor.GoTo(39), Going::kThere);
  EXPECT_EQ(f.ReadHead(cursor), 39U);
  EXPECT_EQ(cursor.BlocksFound(), 1U);

  // A cursor without a KnownBlocks reaches the same blocks through the index.
  BlockCursor without(f.reader);
  for (const std::uint32_t block : {101U, 100U, 60U, 38U}) {
    ASSERT_EQ(f.Go(without, block), Going::kThere) << block;
    EXPECT_EQ(f.ReadHead(without), block);
  }
  EXPECT_EQ(without.BlocksFound(), 4U);
  EXPECT_EQ(without.BlocksKnown(), 0U);
}

TEST(BlockCursor, ReadsOnFromTheLastBlockThatTheIndexLists) {
  constexpr std::uint32_t kIndexed = bn::epub::kSegmentIndexedBlocks;
  Fixture f(kIndexed + 4);
  ASSERT_EQ(f.reader.IndexedBlocks(), kIndexed);
  BlockCursor cursor(f.reader);
  ASSERT_EQ(f.Go(cursor, kIndexed + 2), Going::kThere);
  EXPECT_EQ(cursor.BlocksFound(), 1U);
  EXPECT_EQ(cursor.BlocksPassed(), 3U);
  EXPECT_EQ(cursor.Source(), kIndexed * 100U);  // The position of the last block in the index.
  EXPECT_EQ(f.ReadHead(cursor), kIndexed + 2);

  // The cursor keeps the locations of the blocks that it reads on the way.
  KnownBlocks known;
  BlockCursor keeps(f.reader, &known);
  ASSERT_EQ(f.Go(keeps, kIndexed + 2), Going::kThere);
  EXPECT_EQ(keeps.GoTo(kIndexed + 1), Going::kThere);
  EXPECT_EQ(f.ReadHead(keeps), kIndexed + 1);
  EXPECT_EQ(keeps.BlocksFound(), 1U);
}

TEST(BlockCursor, ReadsThroughTheRestOfABlock) {
  Fixture f(10);
  BlockCursor cursor(f.reader);
  ASSERT_EQ(f.Go(cursor, 3), Going::kThere);
  ASSERT_EQ(f.ReadHead(cursor), 3U);
  cursor.PassRestOf(3);
  Going going = Going::kOnTheWay;
  while (going == Going::kOnTheWay) {
    going = cursor.Step();
  }
  ASSERT_EQ(going, Going::kThere);
  EXPECT_EQ(f.ReadHead(cursor), 4U);
  EXPECT_EQ(cursor.BlocksFound(), 1U);
  EXPECT_EQ(cursor.BlocksPassed(), 1U);
}

TEST(BlockCursor, ReportsAReadThatTheCardFails) {
  Fixture f(2000);
  BlockCursor cursor(f.reader);
  f.storage.failReads = true;
  EXPECT_EQ(f.Go(cursor, 1000), Going::kFailed);
  EXPECT_EQ(cursor.Failure(), SegmentStatus::kStoreFailed);
  EXPECT_FALSE(cursor.Source().has_value());

  // A reader with no chapter open has no index.
  bn::epub::SegmentReader closed{f.readerPage};
  BlockCursor nowhere(closed);
  EXPECT_EQ(nowhere.GoTo(0), Going::kFailed);
  EXPECT_EQ(nowhere.Failure(), SegmentStatus::kDamaged);
}

TEST(KnownBlocks, ReplacesTheOldestEntry) {
  KnownBlocks known;
  EXPECT_EQ(known.PlaceOf(0), nullptr);
  EXPECT_EQ(known.PlaceOf(KnownBlocks::Kept::kNoBlock), nullptr);
  const auto most = static_cast<std::uint32_t>(KnownBlocks::kPlacesKept);
  for (std::uint32_t block = 0; block < most; ++block) {
    known.Keep(block, block * 10, block * 3);
  }
  known.Keep(5, 51, 16);  // Replaces only the block's own entry.
  ASSERT_NE(known.PlaceOf(0), nullptr);
  ASSERT_NE(known.PlaceOf(5), nullptr);
  EXPECT_EQ(known.PlaceOf(5)->offset, 51U);
  EXPECT_EQ(known.PlaceOf(5)->charactersBefore, 16U);
  known.Keep(most, 7, 7);
  EXPECT_EQ(known.PlaceOf(0), nullptr);
  EXPECT_NE(known.PlaceOf(1), nullptr);
  EXPECT_NE(known.PlaceOf(most), nullptr);

  const auto last = static_cast<std::uint32_t>(KnownBlocks::kBlocksRemembered);
  for (std::uint32_t block = 0; block <= last; ++block) {
    known.Remember(block, block == last, static_cast<std::uint16_t>(block));
  }
  EXPECT_EQ(known.Recall(0), nullptr);
  ASSERT_NE(known.Recall(last), nullptr);
  EXPECT_TRUE(known.Recall(last)->keepWithNext);
  EXPECT_EQ(known.Recall(last)->spaceAfter, last);
  ASSERT_NE(known.Recall(1), nullptr);
  EXPECT_FALSE(known.Recall(1)->keepWithNext);

  known.Forget();
  EXPECT_EQ(known.PlaceOf(most), nullptr);
  EXPECT_EQ(known.Recall(last), nullptr);
}

}  // namespace
