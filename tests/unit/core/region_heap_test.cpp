#include "core/region_heap.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <random>
#include <vector>

namespace {

using bn::core::RegionHeap;

constexpr std::size_t kOverhead = RegionHeap::kOverhead;

// Returns how much of the region a piece of `size` bytes uses.
constexpr std::size_t Cost(std::size_t size) { return std::max<std::size_t>(8, (size + 7) / 8 * 8) + kOverhead; }

// A heap over 4 KB of memory that the fixture owns.
struct HeapFixture {
  alignas(8) std::array<std::uint8_t, 4096> memory{};
  RegionHeap heap{memory};

  std::uint8_t* Get(std::size_t size, std::uint8_t fill) {
    auto* piece = static_cast<std::uint8_t*>(heap.Allocate(size));
    EXPECT_NE(piece, nullptr) << size;
    if (piece != nullptr) {
      std::memset(piece, fill, size);
    }
    return piece;
  }
};

bool Holds(const std::uint8_t* piece, std::size_t size, std::uint8_t fill) {
  return std::all_of(piece, piece + size, [fill](std::uint8_t byte) { return byte == fill; });
}

TEST(RegionHeap, StartsEmptyWithAllOfItsMemoryFree) {
  const HeapFixture fixture;
  EXPECT_EQ(fixture.heap.Capacity(), 4096u);
  EXPECT_EQ(fixture.heap.Used(), 0u);
  EXPECT_EQ(fixture.heap.LivePieces(), 0u);
  EXPECT_EQ(fixture.heap.LargestFree(), 4096u - kOverhead);
  EXPECT_TRUE(fixture.heap.IsConsistent());
}

TEST(RegionHeap, AllocatesPiecesThatAreAlignedAndDoNotOverlap) {
  HeapFixture fixture;
  std::vector<std::pair<std::uint8_t*, std::size_t>> pieces;
  std::size_t used = 0;
  for (const std::size_t size : {1u, 7u, 8u, 9u, 100u, 0u, 333u, 64u}) {
    std::uint8_t* piece = fixture.Get(size, static_cast<std::uint8_t>(pieces.size() + 1));
    ASSERT_NE(piece, nullptr);
    EXPECT_EQ(reinterpret_cast<std::uintptr_t>(piece) % RegionHeap::kAlignment, 0u) << size;
    EXPECT_GE(piece, fixture.memory.data());
    EXPECT_LE(piece + size, fixture.memory.data() + fixture.memory.size());
    pieces.emplace_back(piece, size);
    used += Cost(size);
    EXPECT_EQ(fixture.heap.Used(), used) << size;
  }
  // No piece overwrote another.
  for (std::size_t i = 0; i < pieces.size(); ++i) {
    EXPECT_TRUE(Holds(pieces[i].first, pieces[i].second, static_cast<std::uint8_t>(i + 1))) << i;
  }
  EXPECT_EQ(fixture.heap.LivePieces(), pieces.size());
  EXPECT_EQ(fixture.heap.HighWater(), used);
  EXPECT_TRUE(fixture.heap.IsConsistent());
}

TEST(RegionHeap, RejectsWhatDoesNotFitAndCountsIt) {
  HeapFixture fixture;
  EXPECT_EQ(fixture.heap.Allocate(4096), nullptr) << "the overhead must fit as well";
  EXPECT_EQ(fixture.heap.Allocate(SIZE_MAX), nullptr);
  EXPECT_EQ(fixture.heap.Allocate(SIZE_MAX - 3), nullptr);
  EXPECT_EQ(fixture.heap.FailureCount(), 3u);
  EXPECT_EQ(fixture.heap.Used(), 0u);

  // One piece can use the whole region.
  void* all = fixture.heap.Allocate(4096 - kOverhead);
  ASSERT_NE(all, nullptr);
  EXPECT_EQ(fixture.heap.Used(), 4096u);
  EXPECT_EQ(fixture.heap.LargestFree(), 0u);
  EXPECT_EQ(fixture.heap.Allocate(1), nullptr);
  EXPECT_EQ(fixture.heap.Allocate(0), nullptr);
  EXPECT_EQ(fixture.heap.FailureCount(), 5u);
  fixture.heap.Free(all);
  EXPECT_NE(fixture.heap.Allocate(1), nullptr);
  EXPECT_TRUE(fixture.heap.IsConsistent());
}

TEST(RegionHeap, HandlesTheSmallestPieceAtTheVeryEndOfItsMemory) {
  HeapFixture fixture;
  // Leave room for exactly one piece of the smallest size, and then allocate
  // it.
  void* most = fixture.heap.Allocate(4096 - Cost(1) - kOverhead);
  auto* last = static_cast<std::uint8_t*>(fixture.heap.Allocate(1));
  ASSERT_NE(most, nullptr);
  ASSERT_NE(last, nullptr);
  EXPECT_EQ(fixture.heap.Used(), 4096u);
  EXPECT_GT(last + 8, fixture.memory.data() + 4096 - kOverhead) << "it is the last thing in the region";
  // The last piece can grow up to its rounded size, and can be freed.
  EXPECT_EQ(fixture.heap.Resize(last, 8), last);
  EXPECT_EQ(fixture.heap.Resize(last, 9), nullptr);
  fixture.heap.Free(last);
  EXPECT_EQ(fixture.heap.MisuseCount(), 0u);
  EXPECT_EQ(fixture.heap.Used(), 4096u - Cost(1));
  EXPECT_EQ(fixture.heap.LivePieces(), 1u);
  EXPECT_TRUE(fixture.heap.IsConsistent());
}

TEST(RegionHeap, MergesAFreedPieceWithTheFreeSpaceOnEitherSide) {
  // Free four pieces that fill the region, in every possible order. The region
  // must always become one free piece again.
  std::array<int, 4> order = {0, 1, 2, 3};
  do {
    HeapFixture fixture;
    std::array<void*, 4> pieces{};
    pieces[0] = fixture.heap.Allocate(500);
    pieces[1] = fixture.heap.Allocate(700);
    pieces[2] = fixture.heap.Allocate(900);
    pieces[3] = fixture.heap.Allocate(fixture.heap.LargestFree());
    ASSERT_NE(pieces[3], nullptr);
    EXPECT_EQ(fixture.heap.Used(), 4096u);
    for (const int which : order) {
      fixture.heap.Free(pieces.at(static_cast<std::size_t>(which)));
      EXPECT_TRUE(fixture.heap.IsConsistent());
    }
    EXPECT_EQ(fixture.heap.Used(), 0u);
    EXPECT_EQ(fixture.heap.LivePieces(), 0u);
    EXPECT_EQ(fixture.heap.LargestFree(), 4096u - kOverhead) << order[0] << order[1] << order[2] << order[3];
  } while (std::ranges::next_permutation(order).found);
}

TEST(RegionHeap, UsesTheFirstFreeSpaceThatIsBigEnough) {
  HeapFixture fixture;
  void* first = fixture.heap.Allocate(200);
  void* between = fixture.heap.Allocate(50);
  void* second = fixture.heap.Allocate(400);
  void* last = fixture.heap.Allocate(50);
  ASSERT_NE(last, nullptr);
  fixture.heap.Free(first);
  fixture.heap.Free(second);
  // 300 bytes do not fit into the gap of 200, so they go into the gap of 400.
  EXPECT_EQ(fixture.heap.Allocate(300), second);
  // 100 bytes fit into the first gap, and the rest of the gap stays available.
  EXPECT_EQ(fixture.heap.Allocate(100), first);
  void* inTheGap = fixture.heap.Allocate(200 - Cost(100));
  EXPECT_GT(inTheGap, first);
  EXPECT_LT(inTheGap, between);
  EXPECT_TRUE(fixture.heap.IsConsistent());
}

TEST(RegionHeap, ShrinksAPieceInPlaceAndFreesTheRest) {
  HeapFixture fixture;
  std::uint8_t* piece = fixture.Get(1000, 0xAB);
  void* after = fixture.heap.Allocate(100);
  ASSERT_NE(after, nullptr);
  EXPECT_EQ(fixture.heap.Resize(piece, 200), piece);
  EXPECT_TRUE(Holds(piece, 200, 0xAB));
  EXPECT_EQ(fixture.heap.Used(), Cost(200) + Cost(100));
  // The freed bytes between the two pieces are available again.
  void* inBetween = fixture.heap.Allocate(1000 - Cost(200));
  EXPECT_GT(inBetween, static_cast<void*>(piece));
  EXPECT_LT(inBetween, after);

  // If the change is too small for a separate free piece, the piece keeps its
  // size.
  EXPECT_EQ(fixture.heap.Resize(piece, 196), piece);
  EXPECT_EQ(fixture.heap.Resize(piece, 200), piece);
  EXPECT_EQ(fixture.heap.Resize(piece, 0), piece);
  EXPECT_EQ(fixture.heap.Used(), Cost(0) + Cost(100) + Cost(1000 - Cost(200)));
  EXPECT_TRUE(fixture.heap.IsConsistent());
}

TEST(RegionHeap, GrowsAPieceInPlaceWhenTheSpaceAfterItIsFree) {
  HeapFixture fixture;
  std::uint8_t* piece = fixture.Get(100, 0x11);
  // Only free space follows the piece.
  EXPECT_EQ(fixture.heap.Resize(piece, 2000), piece);
  EXPECT_TRUE(Holds(piece, 100, 0x11));
  std::memset(piece, 0x22, 2000);
  EXPECT_EQ(fixture.heap.Used(), Cost(2000));

  // A free piece follows, and then a piece in use. The piece can grow to the
  // end of the gap, and no further.
  void* gap = fixture.heap.Allocate(300);
  std::uint8_t* beyond = fixture.Get(100, 0x33);
  fixture.heap.Free(gap);
  EXPECT_EQ(fixture.heap.Resize(piece, 2000 + Cost(300)), piece);
  EXPECT_TRUE(Holds(piece, 2000, 0x22));
  EXPECT_TRUE(Holds(beyond, 100, 0x33));
  EXPECT_EQ(fixture.heap.Used(), Cost(2000 + Cost(300)) + Cost(100));
  EXPECT_TRUE(fixture.heap.IsConsistent());
}

TEST(RegionHeap, MovesAPieceThatCannotGrowInPlace) {
  HeapFixture fixture;
  std::uint8_t* piece = fixture.Get(100, 0x44);
  std::uint8_t* after = fixture.Get(100, 0x55);
  auto* moved = static_cast<std::uint8_t*>(fixture.heap.Resize(piece, 500));
  ASSERT_NE(moved, nullptr);
  EXPECT_NE(moved, piece);
  EXPECT_TRUE(Holds(moved, 100, 0x44));
  EXPECT_TRUE(Holds(after, 100, 0x55));
  EXPECT_EQ(fixture.heap.Used(), Cost(500) + Cost(100));
  EXPECT_EQ(fixture.heap.HighWater(), Cost(500) + 2 * Cost(100)) << "while it moved, both were allocated";
  // The heap has freed the piece's old bytes.
  EXPECT_EQ(fixture.heap.Allocate(100), piece);
  EXPECT_TRUE(fixture.heap.IsConsistent());
}

TEST(RegionHeap, LeavesAPieceUnchangedWhenItCannotBeResized) {
  HeapFixture fixture;
  std::uint8_t* piece = fixture.Get(1000, 0x66);
  std::uint8_t* after = fixture.Get(100, 0x77);
  EXPECT_EQ(fixture.heap.Resize(piece, 4000), nullptr);
  EXPECT_EQ(fixture.heap.Resize(piece, SIZE_MAX), nullptr);
  EXPECT_EQ(fixture.heap.FailureCount(), 2u);
  EXPECT_TRUE(Holds(piece, 1000, 0x66));
  EXPECT_TRUE(Holds(after, 100, 0x77));
  EXPECT_EQ(fixture.heap.Used(), Cost(1000) + Cost(100));
  EXPECT_TRUE(fixture.heap.IsConsistent());
}

TEST(RegionHeap, AllocatesWhenResizingNullptr) {
  HeapFixture fixture;
  void* piece = fixture.heap.Resize(nullptr, 64);
  ASSERT_NE(piece, nullptr);
  EXPECT_EQ(fixture.heap.Used(), Cost(64));
  EXPECT_EQ(fixture.heap.LivePieces(), 1u);
}

TEST(RegionHeap, IgnoresWhatIsNotAPieceInUseAndCountsIt) {
  HeapFixture fixture;
  std::uint8_t* piece = fixture.Get(64, 0x01);
  std::uint8_t* other = fixture.Get(64, 0x02);
  fixture.heap.Free(nullptr);
  EXPECT_EQ(fixture.heap.MisuseCount(), 0u);

  int elsewhere = 0;
  fixture.heap.Free(&elsewhere);
  fixture.heap.Free(fixture.memory.data());         // The region's first byte, which belongs to a header.
  fixture.heap.Free(piece + 3);                     // Inside a piece, not aligned.
  fixture.heap.Free(piece + 16);                    // Inside a piece, aligned.
  fixture.heap.Free(fixture.memory.data() + 4096);  // One past the end.
  EXPECT_EQ(fixture.heap.Resize(&elsewhere, 10), nullptr);
  EXPECT_EQ(fixture.heap.MisuseCount(), 6u);
  EXPECT_EQ(fixture.heap.Used(), 2 * Cost(64));

  // The second call is a mistake, because the piece is already free.
  fixture.heap.Free(piece);
  fixture.heap.Free(piece);
  EXPECT_EQ(fixture.heap.MisuseCount(), 7u);
  EXPECT_EQ(fixture.heap.Used(), Cost(64));
  EXPECT_EQ(fixture.heap.LivePieces(), 1u);
  EXPECT_TRUE(Holds(other, 64, 0x02));
  EXPECT_TRUE(fixture.heap.IsConsistent());
}

TEST(RegionHeap, CountsAPieceFreedTwiceThoughItsOldRecordStillMarksItInUse) {
  // When the heap frees a piece after free space, it merges the two. The old
  // header stays in memory, inside the larger free piece, and still marks a
  // piece in use. The heap uses only the first half of the memory, so the test
  // can detect a write past its end.
  alignas(8) std::array<std::uint8_t, 8192> memory{};
  std::memset(memory.data() + 4096, 0xEE, 4096);
  RegionHeap heap{std::span(memory).first(4096)};
  void* first = heap.Allocate(64);
  void* second = heap.Allocate(64);
  heap.Free(first);
  heap.Free(second);
  ASSERT_EQ(heap.Used(), 0u);
  ASSERT_EQ(heap.MisuseCount(), 0u);

  heap.Free(second);
  EXPECT_EQ(heap.MisuseCount(), 1u);
  EXPECT_EQ(heap.Resize(second, 32), nullptr);
  EXPECT_EQ(heap.MisuseCount(), 2u);
  EXPECT_EQ(heap.Used(), 0u);
  EXPECT_EQ(heap.LivePieces(), 0u);
  EXPECT_EQ(heap.LargestFree(), heap.Capacity() - kOverhead);
  EXPECT_TRUE(heap.IsConsistent());

  // The heap allocates only memory that it has.
  auto* large = static_cast<std::uint8_t*>(heap.Allocate(4000));
  ASSERT_NE(large, nullptr);
  EXPECT_EQ(heap.Allocate(2000), nullptr);
  EXPECT_GE(large, memory.data());
  EXPECT_LE(large + 4000, memory.data() + 4096);
  EXPECT_TRUE(Holds(memory.data() + 4096, 4096, 0xEE));
}

TEST(RegionHeap, CountsAPieceFromBeforeAResetAsNotInUse) {
  HeapFixture fixture;
  void* first = fixture.heap.Allocate(64);
  void* second = fixture.heap.Allocate(64);
  void* third = fixture.heap.Allocate(200);
  fixture.heap.Reset();

  // The old headers are still in memory, unchanged.
  fixture.heap.Free(third);
  fixture.heap.Free(second);
  fixture.heap.Free(first);
  EXPECT_EQ(fixture.heap.Resize(second, 8), nullptr);
  EXPECT_EQ(fixture.heap.MisuseCount(), 4u);
  EXPECT_EQ(fixture.heap.Used(), 0u);
  EXPECT_EQ(fixture.heap.LivePieces(), 0u);
  EXPECT_EQ(fixture.heap.LargestFree(), fixture.heap.Capacity() - kOverhead);
  EXPECT_TRUE(fixture.heap.IsConsistent());
}

TEST(RegionHeap, IsNotFooledByBytesInsideAPieceThatLookLikeAPiece) {
  // The header of a 16-byte piece in use that follows a 24-byte piece. The
  // owner of a piece can write such bytes into it.
  const std::array<std::uint32_t, 2> looksInUse = {static_cast<std::uint32_t>(Cost(16)) | 1U, 24U};
  HeapFixture fixture;
  std::uint8_t* piece = fixture.Get(256, 0x00);
  std::uint8_t* other = fixture.Get(64, 0x02);
  for (std::size_t at = 16; at + sizeof(looksInUse) <= 256; at += 8) {
    std::memcpy(piece + at, looksInUse.data(), sizeof(looksInUse));
  }

  for (std::size_t at = 24; at < 256; at += 8) {
    fixture.heap.Free(piece + at);
    EXPECT_EQ(fixture.heap.Resize(piece + at, 8), nullptr) << at;
  }
  EXPECT_EQ(fixture.heap.MisuseCount(), 2u * 29u);
  EXPECT_EQ(fixture.heap.Used(), Cost(256) + Cost(64));
  EXPECT_EQ(fixture.heap.LivePieces(), 2u);
  EXPECT_TRUE(Holds(other, 64, 0x02));
  EXPECT_TRUE(fixture.heap.IsConsistent());

  fixture.heap.Free(piece);
  fixture.heap.Free(other);
  EXPECT_EQ(fixture.heap.Used(), 0u);
  EXPECT_TRUE(fixture.heap.IsConsistent());
}

TEST(RegionHeap, IsNotFooledByBytesThatLookLikeAPieceOutsideItOrOffTheAlignment) {
  // The header of a 16-byte piece in use.
  const std::array<std::uint32_t, 2> looksInUse = {16U | 1U, 0U};

  // Put the header past the end of the heap, in memory that only the test uses.
  alignas(8) std::array<std::uint8_t, 4096 + 32> memory{};
  RegionHeap heap{std::span(memory).first(4096)};
  std::memcpy(memory.data() + 4104, looksInUse.data(), sizeof(looksInUse));
  heap.Free(memory.data() + 4112);
  EXPECT_EQ(heap.MisuseCount(), 1u);
  EXPECT_EQ(heap.Resize(memory.data() + 4112, 8), nullptr);
  EXPECT_EQ(heap.MisuseCount(), 2u);
  EXPECT_EQ(heap.Used(), 0u);
  EXPECT_EQ(heap.LivePieces(), 0u);
  EXPECT_TRUE(heap.IsConsistent());

  // Put the header inside a piece, at an offset that is not a multiple of 8.
  auto* piece = static_cast<std::uint8_t*>(heap.Allocate(64));
  ASSERT_NE(piece, nullptr);
  std::memcpy(piece + 4, looksInUse.data(), sizeof(looksInUse));
  heap.Free(piece + 12);
  EXPECT_EQ(heap.MisuseCount(), 3u);
  EXPECT_EQ(heap.Used(), Cost(64));
  EXPECT_EQ(heap.LivePieces(), 1u);
  EXPECT_TRUE(heap.IsConsistent());
}

TEST(RegionHeap, ResetFreesEverythingAndKeepsTheHighWater) {
  HeapFixture fixture;
  ASSERT_NE(fixture.heap.Allocate(1000), nullptr);
  ASSERT_NE(fixture.heap.Allocate(2000), nullptr);
  const std::size_t most = fixture.heap.Used();
  EXPECT_EQ(fixture.heap.HighWaterSinceReset(), most);
  fixture.heap.Reset();
  EXPECT_EQ(fixture.heap.Used(), 0u);
  EXPECT_EQ(fixture.heap.LivePieces(), 0u);
  EXPECT_EQ(fixture.heap.LargestFree(), 4096u - kOverhead);
  EXPECT_EQ(fixture.heap.HighWater(), most);
  EXPECT_EQ(fixture.heap.HighWaterSinceReset(), 0u);
  void* small = fixture.heap.Allocate(100);
  EXPECT_EQ(fixture.heap.HighWaterSinceReset(), Cost(100));
  EXPECT_EQ(fixture.heap.HighWater(), most);
  fixture.heap.Free(small);
  EXPECT_EQ(fixture.heap.HighWaterSinceReset(), Cost(100)) << "the most since the reset, not the current use";
  EXPECT_NE(fixture.heap.Allocate(4096 - kOverhead), nullptr);
  EXPECT_TRUE(fixture.heap.IsConsistent());
}

TEST(RegionHeap, HandlesMemoryThatIsTooSmallOrMisaligned) {
  // Without memory, or with too little for one piece, the heap rejects every
  // request.
  RegionHeap none{std::span<std::uint8_t>()};
  EXPECT_EQ(none.Capacity(), 0u);
  EXPECT_EQ(none.Allocate(1), nullptr);
  EXPECT_EQ(none.LargestFree(), 0u);
  none.Free(nullptr);
  none.Reset();
  EXPECT_TRUE(none.IsConsistent());

  alignas(8) std::array<std::uint8_t, 64> small{};
  RegionHeap tooSmall{std::span(small).first(15)};
  EXPECT_EQ(tooSmall.Capacity(), 0u);
  EXPECT_EQ(tooSmall.Allocate(1), nullptr);

  // If the memory is misaligned and has an odd length, the pieces are still
  // aligned and stay inside it.
  alignas(8) std::array<std::uint8_t, 256> odd{};
  for (std::size_t start = 1; start < 8; ++start) {
    const std::span<std::uint8_t> memory = std::span(odd).subspan(start, 200 + start);
    RegionHeap heap{memory};
    EXPECT_LE(heap.Capacity(), memory.size());
    EXPECT_GE(heap.Capacity() + 15, memory.size());
    auto* piece = static_cast<std::uint8_t*>(heap.Allocate(heap.LargestFree()));
    ASSERT_NE(piece, nullptr) << start;
    EXPECT_EQ(reinterpret_cast<std::uintptr_t>(piece) % 8, 0u);
    EXPECT_GE(piece, memory.data());
    EXPECT_LE(piece + (heap.Capacity() - kOverhead), memory.data() + memory.size());
    EXPECT_TRUE(heap.IsConsistent());
  }
}

TEST(RegionHeap, DetectsOverwrittenRecords) {
  HeapFixture fixture;
  ASSERT_NE(fixture.heap.Allocate(100), nullptr);
  ASSERT_NE(fixture.heap.Allocate(100), nullptr);
  ASSERT_TRUE(fixture.heap.IsConsistent());
  // Change the size in the header of the second piece, which starts where the
  // first piece ends.
  fixture.memory.at(Cost(100)) ^= 0x10U;
  EXPECT_FALSE(fixture.heap.IsConsistent());
  fixture.memory.at(Cost(100)) ^= 0x10U;
  EXPECT_TRUE(fixture.heap.IsConsistent());
  // Change that header's size of the previous piece.
  fixture.memory.at(Cost(100) + 4) ^= 0x08U;
  EXPECT_FALSE(fixture.heap.IsConsistent());
}

// Writes a header at `offset`: the size of the piece, whether it is in use, and
// the size of the previous piece.
void WriteHeader(std::span<std::uint8_t> memory, std::size_t offset, std::size_t size, bool inUse,
                 std::size_t previous) {
  const std::array<std::uint32_t, 2> header = {static_cast<std::uint32_t>(size) | (inUse ? 1U : 0U),
                                               static_cast<std::uint32_t>(previous)};
  std::memcpy(memory.data() + offset, header.data(), sizeof(header));
}

TEST(RegionHeap, StopsLookingForRoomAtAnOverwrittenRecord) {
  // Allocate() and LargestFree() walk the headers from the start of the region.
  // They must stop at an impossible size. With a size of 0, the walk would
  // never advance. With a size that is too small, too large, or not a multiple
  // of 8, it could read a header from a wrong offset. For example, 4,092 would
  // lead to a header that ends past the heap's 4,096 bytes.
  for (const std::uint32_t wrong : {0U, 4U, 12U, 0x7FFF'FFF8U, 0xFFFF'FFF8U, static_cast<std::uint32_t>(Cost(100) + 8),
                                    static_cast<std::uint32_t>(Cost(100) + 4), 4092U}) {
    HeapFixture fixture;
    ASSERT_NE(fixture.heap.Allocate(100), nullptr);
    ASSERT_NE(fixture.heap.Allocate(40), nullptr);
    const std::uint32_t failures = fixture.heap.FailureCount();
    // Overwrite the size in the first header, with the bit that marks a piece
    // in use.
    const std::uint32_t written = wrong | 1U;
    std::memcpy(fixture.memory.data(), &written, sizeof(written));

    EXPECT_EQ(fixture.heap.Allocate(40), nullptr) << wrong;
    EXPECT_EQ(fixture.heap.FailureCount(), failures + 1) << wrong;
    EXPECT_EQ(fixture.heap.LargestFree(), 0u) << wrong;
    EXPECT_FALSE(fixture.heap.IsConsistent()) << wrong;
  }
}

TEST(RegionHeap, RejectsAPieceItCannotReachPastAnOverwrittenRecord) {
  // To find a piece, the heap walks the headers before it. If a write changed
  // one of them, the walk stops early or misses the piece, and the heap rejects
  // the pointer.
  const std::array<std::uint32_t, 7> wrongSizes = {
      0U,
      4U,
      12U,
      0x7FFF'FFF8U,                                      // Too small for a piece, or larger than the heap.
      static_cast<std::uint32_t>(Cost(100) + 8),         // Ends inside the second piece.
      static_cast<std::uint32_t>(Cost(100) + Cost(40)),  // Ends where the third piece begins.
      static_cast<std::uint32_t>(Cost(100) + 4)};        // Not a multiple of 8.
  for (const std::uint32_t wrong : wrongSizes) {
    HeapFixture fixture;
    ASSERT_NE(fixture.heap.Allocate(100), nullptr);
    void* second = fixture.heap.Allocate(40);
    ASSERT_NE(fixture.heap.Allocate(40), nullptr);
    // Overwrite the size in the first header, with the bit that marks a piece
    // in use.
    const std::uint32_t written = wrong | 1U;
    std::memcpy(fixture.memory.data(), &written, sizeof(written));

    fixture.heap.Free(second);
    EXPECT_EQ(fixture.heap.Resize(second, 8), nullptr) << wrong;
    EXPECT_EQ(fixture.heap.MisuseCount(), 2u) << wrong;
    EXPECT_EQ(fixture.heap.LivePieces(), 3u) << wrong;
    EXPECT_FALSE(fixture.heap.IsConsistent()) << wrong;
  }

  // This size would send the walk back to the start, where it would loop
  // forever: added to the offset of the second piece, it overflows to 0.
  {
    HeapFixture fixture;
    ASSERT_NE(fixture.heap.Allocate(100), nullptr);
    ASSERT_NE(fixture.heap.Allocate(40), nullptr);
    void* third = fixture.heap.Allocate(40);
    const std::uint32_t written = (0U - static_cast<std::uint32_t>(Cost(100))) | 1U;
    std::memcpy(fixture.memory.data() + Cost(100), &written, sizeof(written));
    fixture.heap.Free(third);
    EXPECT_EQ(fixture.heap.MisuseCount(), 1u);
    EXPECT_FALSE(fixture.heap.IsConsistent());
  }

  // This size would send the walk into the middle of free space, where there is
  // no header.
  {
    HeapFixture fixture;
    ASSERT_NE(fixture.heap.Allocate(100), nullptr);
    void* second = fixture.heap.Allocate(200);
    void* third = fixture.heap.Allocate(40);
    fixture.heap.Free(second);
    const std::uint32_t written = static_cast<std::uint32_t>(Cost(100) + 64) | 1U;
    std::memcpy(fixture.memory.data(), &written, sizeof(written));
    fixture.heap.Free(third);
    EXPECT_EQ(fixture.heap.MisuseCount(), 1u);
    EXPECT_EQ(fixture.heap.LivePieces(), 2u);
    EXPECT_FALSE(fixture.heap.IsConsistent());
  }
}

// Three adjacent pieces in use, with free space after them, each filled with a
// different byte. The heap uses only the first half of the memory, so the test
// can detect a write past its end.
struct ThreePieces {
  static constexpr std::size_t kSize = 40;

  ThreePieces() {
    std::memset(memory.data() + kHeapBytes, kPast, kHeapBytes);
    for (std::size_t i = 0; i < pieces.size(); ++i) {
      pieces[i] = static_cast<std::uint8_t*>(heap.Allocate(kSize));
      std::memset(pieces[i], Fill(i), kSize);
    }
  }

  static std::uint8_t Fill(std::size_t piece) { return static_cast<std::uint8_t>(0xA1U + piece); }

  // These overwrite one word of a piece's header: its size, whose lowest bit
  // marks a piece in use, or the size of the previous piece.
  void OverwriteSize(std::size_t piece, std::uint32_t value) { Overwrite((piece * Cost(kSize)), value); }
  void OverwritePrevious(std::size_t piece, std::uint32_t value) { Overwrite((piece * Cost(kSize)) + 4, value); }

  // Checks that piece `piece` and the memory after the heap still have the
  // contents that the test wrote.
  void ExpectUntouched(std::size_t piece, std::uint32_t wrong) const {
    EXPECT_TRUE(Holds(pieces.at(piece), kSize, Fill(piece))) << "piece " << piece << ", " << wrong;
    EXPECT_TRUE(Holds(memory.data() + kHeapBytes, kHeapBytes, kPast)) << wrong;
  }

  // Allocates everything that is left, and checks that no allocation overlaps
  // piece `piece` or is outside the heap.
  void ExpectNothingGivenTwice(std::size_t piece, std::uint32_t wrong) {
    for (const std::size_t size : {400U, 40U, 8U}) {
      while (auto* at = static_cast<std::uint8_t*>(heap.Allocate(size))) {
        ASSERT_TRUE(at >= memory.data() && at + size <= memory.data() + kHeapBytes) << wrong;
        ASSERT_TRUE(at + size <= pieces.at(piece) || at >= pieces.at(piece) + kSize)
            << "piece " << piece << ", " << wrong;
        std::memset(at, 0x5A, size);
      }
    }
    ExpectUntouched(piece, wrong);
  }

  static constexpr std::size_t kHeapBytes = 4096;
  static constexpr std::uint8_t kPast = 0xEE;
  alignas(8) std::array<std::uint8_t, 2 * kHeapBytes> memory{};
  RegionHeap heap{std::span<std::uint8_t>(memory).first(kHeapBytes)};
  std::array<std::uint8_t*, 3> pieces{};

 private:
  void Overwrite(std::size_t offset, std::uint32_t value) {
    std::memcpy(memory.data() + offset, &value, sizeof(value));
  }
};

// The size of two of the pieces, as a header would store it.
constexpr auto kTwoPieces = static_cast<std::uint32_t>(2 * Cost(ThreePieces::kSize));

// Wrong sizes for a header, with the lowest bit clear, as in a free piece. Each
// is text, too small, not a multiple of 8, larger than the heap, or a valid
// size that is not this piece's.
constexpr std::array<std::uint32_t, 10> kWrongFreeSizes = {0x6262'6262U, 0U,           8U,  12U,        44U,
                                                           0x7FFF'FFF8U, 0xFFFF'FFF8U, 16U, kTwoPieces, 2048U};

TEST(RegionHeap, DoesNotGrowAPieceIntoOneWhoseRecordWasOverwritten) {
  // The library writes four bytes past the end of the first piece, over the
  // size of the second.
  for (const std::uint32_t wrong : kWrongFreeSizes) {
    ThreePieces f;
    f.OverwriteSize(1, wrong);
    EXPECT_NE(f.heap.Resize(f.pieces[0], 60), f.pieces[0]) << wrong;
    f.ExpectUntouched(0, wrong);
    f.ExpectUntouched(1, wrong);
    f.ExpectUntouched(2, wrong);
    // The piece can still shrink in place.
    EXPECT_EQ(f.heap.Resize(f.pieces[0], 8), f.pieces[0]) << wrong;
    f.ExpectNothingGivenTwice(1, wrong);
    f.ExpectUntouched(2, wrong);
  }
}

TEST(RegionHeap, FreesAPieceWithoutThePieceAfterItWhoseRecordWasOverwritten) {
  for (const std::uint32_t wrong : kWrongFreeSizes) {
    ThreePieces f;
    f.OverwriteSize(1, wrong);
    f.heap.Free(f.pieces[0]);
    EXPECT_EQ(f.heap.MisuseCount(), 0u) << wrong;
    EXPECT_EQ(f.heap.Used(), 2 * Cost(ThreePieces::kSize)) << wrong;
    EXPECT_EQ(f.heap.Allocate(ThreePieces::kSize), f.pieces[0]) << wrong;
    f.ExpectNothingGivenTwice(1, wrong);
    f.ExpectUntouched(2, wrong);
  }
}

TEST(RegionHeap, DoesNotAllocateAPieceInUseWhoseRecordWasOverwritten) {
  // The second header marks its piece as free, with a size that the next header
  // does not confirm.
  for (const std::uint32_t wrong : kWrongFreeSizes) {
    ThreePieces f;
    f.OverwriteSize(1, wrong);
    EXPECT_EQ(f.heap.Allocate(8), nullptr) << wrong;
    // Some wrong sizes lead the walk to the free space after the third piece.
    // The heap can still allocate that space, and LargestFree() must count
    // nothing else.
    if (const std::size_t largest = f.heap.LargestFree(); largest != 0) {
      EXPECT_GT(static_cast<std::uint8_t*>(f.heap.Allocate(largest)), f.pieces[2]) << wrong;
    }
    f.ExpectNothingGivenTwice(1, wrong);
    f.ExpectUntouched(0, wrong);
    f.ExpectUntouched(2, wrong);
  }
}

TEST(RegionHeap, FreesAPieceWithoutThePieceBeforeItWhereItsRecordOfThatOneWasOverwritten) {
  // The second piece is free, and a write overwrites its size in the third
  // piece's header. With the wrong sizes, the previous piece would cover the
  // first two pieces, start inside the first piece, or start before the heap,
  // or the size is impossible. The first piece contains bytes that look like
  // headers of free pieces.
  constexpr std::size_t kSize = ThreePieces::kSize;
  for (const std::uint32_t wrong :
       {0U, 4U, 8U, 12U, 16U, static_cast<std::uint32_t>(Cost(kSize) + 4), static_cast<std::uint32_t>(Cost(kSize) + 8),
        static_cast<std::uint32_t>(Cost(kSize) + 16), static_cast<std::uint32_t>(2 * Cost(kSize)),
        static_cast<std::uint32_t>(3 * Cost(kSize)), 0x6262'6262U, 0x7FFF'FFF8U, 0xFFFF'FFF8U}) {
    ThreePieces f;
    const std::array<std::uint32_t, 2> looksFree = {static_cast<std::uint32_t>(Cost(kSize)), 0U};
    for (std::size_t at = 0; at + sizeof(looksFree) <= kSize; at += sizeof(looksFree)) {
      std::memcpy(f.pieces[0] + at, looksFree.data(), sizeof(looksFree));
    }
    std::array<std::uint8_t, kSize> held{};
    std::memcpy(held.data(), f.pieces[0], kSize);
    f.heap.Free(f.pieces[1]);
    f.OverwritePrevious(2, wrong);
    f.heap.Free(f.pieces[2]);
    EXPECT_EQ(f.heap.Used(), Cost(kSize)) << wrong;
    while (auto* at = static_cast<std::uint8_t*>(f.heap.Allocate(8))) {
      ASSERT_TRUE(at >= f.pieces[1] && at + 8 <= f.memory.data() + ThreePieces::kHeapBytes) << wrong;
      std::memset(at, 0x5A, 8);
    }
    EXPECT_EQ(std::memcmp(held.data(), f.pieces[0], kSize), 0) << wrong;
    EXPECT_TRUE(Holds(f.memory.data() + ThreePieces::kHeapBytes, ThreePieces::kHeapBytes, ThreePieces::kPast)) << wrong;
  }
}

TEST(RegionHeap, RejectsAPieceWhoseOwnSizeWasOverwritten) {
  // A write past the end of the first piece overwrites the size of the second,
  // and keeps it marked as in use. The third header has the old size, so the
  // heap rejects every call with the second piece.
  constexpr std::size_t kSize = ThreePieces::kSize;
  for (const std::uint32_t wrong :
       {16U, static_cast<std::uint32_t>(Cost(kSize) - 8), static_cast<std::uint32_t>(Cost(kSize) + 8),
        static_cast<std::uint32_t>(2 * Cost(kSize)), 2048U}) {
    ThreePieces f;
    f.OverwriteSize(1, wrong | 1U);
    f.heap.Free(f.pieces[1]);
    EXPECT_EQ(f.heap.Resize(f.pieces[1], 8), nullptr) << wrong;
    EXPECT_EQ(f.heap.Resize(f.pieces[1], 100), nullptr) << wrong;
    EXPECT_EQ(f.heap.MisuseCount(), 3u) << wrong;
    EXPECT_EQ(f.heap.Used(), 3 * Cost(kSize)) << wrong;
    f.ExpectNothingGivenTwice(1, wrong);
    f.ExpectUntouched(0, wrong);
    f.ExpectUntouched(2, wrong);
  }
}

TEST(RegionHeap, DetectsRecordsThatAgreeWithEachOtherButNotWithItsCounts) {
  // Three adjacent pieces are in use from the start of the region. The changes
  // below keep the headers consistent with each other, so only the heap's own
  // counts can reveal them.
  HeapFixture fixture;
  ASSERT_NE(fixture.heap.Allocate(100), nullptr);
  void* second = fixture.heap.Allocate(100);
  ASSERT_NE(fixture.heap.Allocate(100), nullptr);
  ASSERT_TRUE(fixture.heap.IsConsistent());
  const std::size_t cost = Cost(100);

  // Merge the first two pieces into one piece in use. The number of bytes in
  // use is the same, but there is one piece fewer.
  WriteHeader(fixture.memory, 0, 2 * cost, true, 0);
  WriteHeader(fixture.memory, 2 * cost, cost, true, 2 * cost);
  EXPECT_FALSE(fixture.heap.IsConsistent());
  WriteHeader(fixture.memory, 0, cost, true, 0);
  WriteHeader(fixture.memory, 2 * cost, cost, true, cost);
  ASSERT_TRUE(fixture.heap.IsConsistent());

  // Free the second piece, and extend the first over it. The number of pieces
  // is right, but there are more bytes in use.
  fixture.heap.Free(second);
  ASSERT_TRUE(fixture.heap.IsConsistent());
  WriteHeader(fixture.memory, 0, 2 * cost, true, 0);
  WriteHeader(fixture.memory, 2 * cost, cost, true, 2 * cost);
  EXPECT_FALSE(fixture.heap.IsConsistent());
}

// Makes thousands of random requests, and checks the heap against a separate
// list. Every piece must keep its contents until the test frees it, and the
// headers must stay consistent.
TEST(RegionHeap, SurvivesALongRunOfRequestsOfEveryKind) {
  alignas(8) static std::array<std::uint8_t, 24'576> memory{};
  RegionHeap heap{memory};
  struct Piece {
    std::uint8_t* at;
    std::size_t size;
    std::uint8_t fill;
  };
  std::vector<Piece> pieces;
  std::mt19937 rng(20261113);  // NOLINT(bugprone-random-generator-seed): a fixed seed makes a failure reproducible.
  const auto below = [&rng](std::size_t limit) -> std::size_t { return rng() % limit; };
  const auto someSize = [&below]() -> std::size_t {
    switch (below(10)) {
      case 0:
        return below(4000);  // A buffer.
      case 1:
        return 0;
      default:
        return below(120);  // The small allocations that a parser keeps.
    }
  };
  std::size_t refused = 0;
  for (int step = 0; step < 30'000; ++step) {
    const std::size_t choice = below(10);
    if (pieces.empty() || choice < 4) {
      const std::size_t size = someSize();
      auto* at = static_cast<std::uint8_t*>(heap.Allocate(size));
      if (at == nullptr) {
        ++refused;
      } else {
        const auto fill = static_cast<std::uint8_t>(step);
        std::memset(at, fill, size);
        pieces.push_back({at, size, fill});
      }
    } else if (choice < 7) {
      const std::size_t which = below(pieces.size());
      ASSERT_TRUE(Holds(pieces[which].at, pieces[which].size, pieces[which].fill)) << step;
      heap.Free(pieces[which].at);
      pieces[which] = pieces.back();
      pieces.pop_back();
    } else {
      Piece& piece = pieces[below(pieces.size())];
      const std::size_t size = someSize();
      auto* at = static_cast<std::uint8_t*>(heap.Resize(piece.at, size));
      if (at == nullptr) {
        ++refused;
        ASSERT_TRUE(Holds(piece.at, piece.size, piece.fill)) << step;
      } else {
        ASSERT_TRUE(Holds(at, std::min(size, piece.size), piece.fill)) << step;
        const auto fill = static_cast<std::uint8_t>(step);
        std::memset(at, fill, size);
        piece = {at, size, fill};
      }
    }
    if (step % 16 == 0) {
      ASSERT_TRUE(heap.IsConsistent()) << step;
      ASSERT_EQ(heap.LivePieces(), pieces.size()) << step;
      ASSERT_LE(heap.Used(), heap.Capacity());
    }
  }
  EXPECT_GT(refused, 10u) << "the run should have filled the heap now and then";
  EXPECT_EQ(heap.FailureCount(), refused);
  EXPECT_EQ(heap.MisuseCount(), 0u);
  for (const Piece& piece : pieces) {
    ASSERT_TRUE(Holds(piece.at, piece.size, piece.fill));
    heap.Free(piece.at);
  }
  EXPECT_EQ(heap.Used(), 0u);
  EXPECT_EQ(heap.LargestFree(), heap.Capacity() - kOverhead);
  EXPECT_TRUE(heap.IsConsistent());
}

TEST(RegionHeap, SurvivesALongRunInWhichWhatIsFreedIsOftenNotAPieceInUse) {
  // This run also makes mistakes. It frees and resizes pieces that it freed
  // long before, and frees addresses inside pieces that it still has. The heap
  // must count each mistake and change nothing.
  alignas(8) static std::array<std::uint8_t, 16'384> memory{};
  RegionHeap heap{memory};
  struct Piece {
    std::uint8_t* at;
    std::size_t size;
    std::uint8_t fill;
  };
  std::vector<Piece> pieces;
  std::vector<std::uint8_t*> givenBack;
  std::mt19937 rng(20261114);  // NOLINT(bugprone-random-generator-seed): a fixed seed makes a failure reproducible.
  const auto below = [&rng](std::size_t limit) -> std::size_t { return rng() % limit; };
  const auto inUse = [&pieces](const std::uint8_t* at) {
    return std::ranges::any_of(pieces, [at](const Piece& piece) { return piece.at == at; });
  };
  std::uint32_t mistakes = 0;
  for (int step = 0; step < 20'000; ++step) {
    const std::size_t choice = below(12);
    if (pieces.empty() || choice < 4) {
      const std::size_t size = below(10) == 0 ? below(2000) : below(120);
      auto* at = static_cast<std::uint8_t*>(heap.Allocate(size));
      if (at != nullptr) {
        const auto fill = static_cast<std::uint8_t>(step);
        std::memset(at, fill, size);
        pieces.push_back({at, size, fill});
      }
    } else if (choice < 7) {
      const std::size_t which = below(pieces.size());
      ASSERT_TRUE(Holds(pieces[which].at, pieces[which].size, pieces[which].fill)) << step;
      heap.Free(pieces[which].at);
      givenBack.push_back(pieces[which].at);
      pieces[which] = pieces.back();
      pieces.pop_back();
    } else if (choice < 10 && !givenBack.empty()) {
      // The heap may have allocated a new piece at this address, which would
      // make the pointer valid. The test skips such a piece.
      std::uint8_t* old = givenBack[below(givenBack.size())];
      if (!inUse(old)) {
        if (below(2) == 0) {
          heap.Free(old);
        } else {
          ASSERT_EQ(heap.Resize(old, below(200)), nullptr) << step;
        }
        ++mistakes;
      }
    } else {
      const Piece& piece = pieces[below(pieces.size())];
      if (piece.size >= 16) {
        heap.Free(piece.at + 8 * (1 + below(piece.size / 8 - 1)));
        ++mistakes;
      }
    }
    ASSERT_EQ(heap.MisuseCount(), mistakes) << step;
    if (step % 16 == 0) {
      ASSERT_TRUE(heap.IsConsistent()) << step;
      ASSERT_EQ(heap.LivePieces(), pieces.size()) << step;
    }
  }
  EXPECT_GT(mistakes, 5'000u);
  for (const Piece& piece : pieces) {
    ASSERT_TRUE(Holds(piece.at, piece.size, piece.fill));
    heap.Free(piece.at);
  }
  EXPECT_EQ(heap.Used(), 0u);
  EXPECT_EQ(heap.LargestFree(), heap.Capacity() - kOverhead);
  EXPECT_TRUE(heap.IsConsistent());
}

#if defined(BN_REGION_HEAP_GUARDS)
// In a build with AddressSanitizer, the heap poisons the memory that it has not
// allocated. AddressSanitizer then reports a library that writes past the end
// of its memory, as it would on the general heap.
using RegionHeapDeathTest = testing::Test;

TEST_F(RegionHeapDeathTest, CatchesAWritePastTheEndOfAPiece) {
  HeapFixture fixture;
  auto* piece = static_cast<volatile std::uint8_t*>(fixture.heap.Allocate(20));
  ASSERT_NE(piece, nullptr);
  piece[19] = 1;  // The last byte requested.
  EXPECT_DEATH(piece[20] = 1, "use-after-poison");
  EXPECT_DEATH(piece[31] = 1, "use-after-poison");
}

TEST_F(RegionHeapDeathTest, CatchesAPieceUsedAfterItWasFreedOrShrunk) {
  HeapFixture fixture;
  auto* piece = static_cast<volatile std::uint8_t*>(fixture.heap.Allocate(100));
  auto* shrunk = static_cast<volatile std::uint8_t*>(fixture.heap.Allocate(100));
  ASSERT_NE(shrunk, nullptr);
  fixture.heap.Free(const_cast<std::uint8_t*>(piece));
  EXPECT_DEATH(piece[0] = 1, "use-after-poison");
  ASSERT_EQ(fixture.heap.Resize(const_cast<std::uint8_t*>(shrunk), 10), shrunk);
  shrunk[9] = 1;
  EXPECT_DEATH(shrunk[10] = 1, "use-after-poison");
  // After the piece grows again in place, those bytes are valid again.
  ASSERT_EQ(fixture.heap.Resize(const_cast<std::uint8_t*>(shrunk), 60), shrunk);
  shrunk[59] = 1;
  EXPECT_DEATH(shrunk[60] = 1, "use-after-poison");
}

TEST(RegionHeap, LeavesItsMemoryFreeToUseWhenItIsDestroyed) {
  alignas(8) std::array<std::uint8_t, 1024> memory{};
  {
    RegionHeap heap{memory};
    ASSERT_NE(heap.Allocate(100), nullptr);
  }
  std::memset(memory.data(), 0x5A, memory.size());
  EXPECT_EQ(memory[1000], 0x5A);
}
#endif

}  // namespace
