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

// How much of the region a piece of `size` bytes occupies.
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
  // Each piece still holds what the test wrote into it: none overwrote another.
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

  // The whole region in one piece, after which no room is left.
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
  // Everything except room for one piece of the smallest size, then that piece.
  void* most = fixture.heap.Allocate(4096 - Cost(1) - kOverhead);
  auto* last = static_cast<std::uint8_t*>(fixture.heap.Allocate(1));
  ASSERT_NE(most, nullptr);
  ASSERT_NE(last, nullptr);
  EXPECT_EQ(fixture.heap.Used(), 4096u);
  EXPECT_GT(last + 8, fixture.memory.data() + 4096 - kOverhead) << "it is the last thing in the region";
  // The last piece can grow as far as its room allows, and can be freed.
  EXPECT_EQ(fixture.heap.Resize(last, 8), last);
  EXPECT_EQ(fixture.heap.Resize(last, 9), nullptr);
  fixture.heap.Free(last);
  EXPECT_EQ(fixture.heap.MisuseCount(), 0u);
  EXPECT_EQ(fixture.heap.Used(), 4096u - Cost(1));
  EXPECT_EQ(fixture.heap.LivePieces(), 1u);
  EXPECT_TRUE(fixture.heap.IsConsistent());
}

TEST(RegionHeap, MergesAFreedPieceWithTheFreeSpaceOnEitherSide) {
  // Three pieces and then the rest, freed in every order: whatever the order,
  // the whole region ends as one free piece again.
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
  } while (std::next_permutation(order.begin(), order.end()));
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
  // 300 bytes do not fit where the 200 were, and go where the 400 were.
  EXPECT_EQ(fixture.heap.Allocate(300), second);
  // 100 bytes fit in the first gap, and the rest of it can still be allocated.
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
  // The freed bytes can be allocated again, between the two pieces.
  void* inBetween = fixture.heap.Allocate(1000 - Cost(200));
  EXPECT_GT(inBetween, static_cast<void*>(piece));
  EXPECT_LT(inBetween, after);

  // A change too small to make a free piece from leaves the piece as it is.
  EXPECT_EQ(fixture.heap.Resize(piece, 196), piece);
  EXPECT_EQ(fixture.heap.Resize(piece, 200), piece);
  EXPECT_EQ(fixture.heap.Resize(piece, 0), piece);
  EXPECT_EQ(fixture.heap.Used(), Cost(0) + Cost(100) + Cost(1000 - Cost(200)));
  EXPECT_TRUE(fixture.heap.IsConsistent());
}

TEST(RegionHeap, GrowsAPieceInPlaceWhenTheSpaceAfterItIsFree) {
  HeapFixture fixture;
  std::uint8_t* piece = fixture.Get(100, 0x11);
  // Nothing after it but free space.
  EXPECT_EQ(fixture.heap.Resize(piece, 2000), piece);
  EXPECT_TRUE(Holds(piece, 100, 0x11));
  std::memset(piece, 0x22, 2000);
  EXPECT_EQ(fixture.heap.Used(), Cost(2000));

  // A free piece after it, with a piece in use beyond that: the piece can grow
  // into the gap, exactly to the gap's end, and no further.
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
  // Its old place is free again.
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
  fixture.heap.Free(piece + 3);                     // Not where a piece starts,
  fixture.heap.Free(piece + 16);                    // and neither is this, though it is aligned.
  fixture.heap.Free(fixture.memory.data() + 4096);  // One past the end.
  EXPECT_EQ(fixture.heap.Resize(&elsewhere, 10), nullptr);
  EXPECT_EQ(fixture.heap.MisuseCount(), 6u);
  EXPECT_EQ(fixture.heap.Used(), 2 * Cost(64));

  // Freed twice: the second time, it is no longer a piece in use.
  fixture.heap.Free(piece);
  fixture.heap.Free(piece);
  EXPECT_EQ(fixture.heap.MisuseCount(), 7u);
  EXPECT_EQ(fixture.heap.Used(), Cost(64));
  EXPECT_EQ(fixture.heap.LivePieces(), 1u);
  EXPECT_TRUE(Holds(other, 64, 0x02));
  EXPECT_TRUE(fixture.heap.IsConsistent());
}

TEST(RegionHeap, CountsAPieceFreedTwiceThoughItsOldRecordStillMarksItInUse) {
  // A piece freed next to free space before it merges into that space, and its
  // own record stays where it was, inside the larger free piece, still marking
  // it in use. The heap's memory here is the first half of the test's memory,
  // so that anything written past its end shows.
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

  // What the heap allocates afterward lies inside its memory, and is no more
  // than it has.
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

  // Their records are still in memory, unchanged.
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
  // The holder of a piece may write anything in it. These are the bytes in
  // front of a 16-byte piece in use that follows a 24-byte piece.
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
  // The bytes in front of a 16-byte piece in use.
  const std::array<std::uint32_t, 2> looksInUse = {16U | 1U, 0U};

  // Past the end of the heap's memory, in memory that only the test uses.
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

  // Inside a piece, where no piece can start.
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
  // No memory, or too little to hold one piece: the heap fails every request.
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

  // Memory that starts off the alignment and has an odd length: the pieces are
  // still aligned, and stay inside it.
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
  // The second piece's record of its own size, which begins where the
  // first piece ends.
  fixture.memory.at(Cost(100)) ^= 0x10U;
  EXPECT_FALSE(fixture.heap.IsConsistent());
  fixture.memory.at(Cost(100)) ^= 0x10U;
  EXPECT_TRUE(fixture.heap.IsConsistent());
  // And its record of the size of the piece before it.
  fixture.memory.at(Cost(100) + 4) ^= 0x08U;
  EXPECT_FALSE(fixture.heap.IsConsistent());
}

// Writes a piece's header at `offset` in `memory`: its size, whether it is in
// use, and the size of the piece before it.
void WriteHeader(std::span<std::uint8_t> memory, std::size_t offset, std::size_t size, bool inUse,
                 std::size_t previous) {
  const std::array<std::uint32_t, 2> header = {static_cast<std::uint32_t>(size) | (inUse ? 1U : 0U),
                                               static_cast<std::uint32_t>(previous)};
  std::memcpy(memory.data() + offset, header.data(), sizeof(header));
}

TEST(RegionHeap, StopsLookingForRoomAtAnOverwrittenRecord) {
  // Allocate() and LargestFree() walk the records of the pieces from the
  // first. A record whose size is zero would keep the walk where it is
  // forever; one that is too small to be a piece, or larger than what is left
  // of the heap, would lead it astray; and one that is not a whole number of
  // units could lead it to a record that ends past the heap, as 4,092 does in
  // a heap of 4,096. The walk ends there, and the request fails.
  for (const std::uint32_t wrong : {0U, 4U, 12U, 0x7FFF'FFF8U, 0xFFFF'FFF8U, static_cast<std::uint32_t>(Cost(100) + 8),
                                    static_cast<std::uint32_t>(Cost(100) + 4), 4092U}) {
    HeapFixture fixture;
    ASSERT_NE(fixture.heap.Allocate(100), nullptr);
    ASSERT_NE(fixture.heap.Allocate(40), nullptr);
    const std::uint32_t failures = fixture.heap.FailureCount();
    // The first piece's record of its own size, with the mark that it is in use.
    const std::uint32_t written = wrong | 1U;
    std::memcpy(fixture.memory.data(), &written, sizeof(written));

    EXPECT_EQ(fixture.heap.Allocate(40), nullptr) << wrong;
    EXPECT_EQ(fixture.heap.FailureCount(), failures + 1) << wrong;
    EXPECT_EQ(fixture.heap.LargestFree(), 0u) << wrong;
    EXPECT_FALSE(fixture.heap.IsConsistent()) << wrong;
  }
}

TEST(RegionHeap, RejectsAPieceItCannotReachPastAnOverwrittenRecord) {
  // The heap reaches a piece by walking the records of the pieces before it.
  // When one of those records has been overwritten, the walk ends early, leads
  // nowhere, or passes the piece, and the heap does not accept the pointer as a
  // piece.
  const std::array<std::uint32_t, 7> wrongSizes = {
      0U,
      4U,
      12U,
      0x7FFF'FFF8U,                                      // Too small to be a piece, or larger than the heap.
      static_cast<std::uint32_t>(Cost(100) + 8),         // Ends inside the second piece.
      static_cast<std::uint32_t>(Cost(100) + Cost(40)),  // Ends where the third begins.
      static_cast<std::uint32_t>(Cost(100) + 4)};        // Not a whole number of units.
  for (const std::uint32_t wrong : wrongSizes) {
    HeapFixture fixture;
    ASSERT_NE(fixture.heap.Allocate(100), nullptr);
    void* second = fixture.heap.Allocate(40);
    ASSERT_NE(fixture.heap.Allocate(40), nullptr);
    // The first piece's record of its own size, with the mark that it is in use.
    const std::uint32_t written = wrong | 1U;
    std::memcpy(fixture.memory.data(), &written, sizeof(written));

    fixture.heap.Free(second);
    EXPECT_EQ(fixture.heap.Resize(second, 8), nullptr) << wrong;
    EXPECT_EQ(fixture.heap.MisuseCount(), 2u) << wrong;
    EXPECT_EQ(fixture.heap.LivePieces(), 3u) << wrong;
    EXPECT_FALSE(fixture.heap.IsConsistent()) << wrong;
  }

  // A record that sends the walk back to the start, where it would loop
  // forever: the test overwrites the second piece's size with a value that,
  // added to the piece's offset, gives 0.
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

  // And one that sends the walk into the middle of free space, where there is
  // no record to read.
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

// A heap in the first half of the test's memory, so that anything it writes
// past its end shows, with three pieces in use from its start and free space
// after them. Each piece holds bytes of its own.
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

  // Overwrites a word of a piece's record: its size, with the mark that it is
  // in use in the lowest bit, or the size of the piece before it.
  void OverwriteSize(std::size_t piece, std::uint32_t value) { Overwrite((piece * Cost(kSize)), value); }
  void OverwritePrevious(std::size_t piece, std::uint32_t value) { Overwrite((piece * Cost(kSize)) + 4, value); }

  // Checks that piece `piece` and the memory past the heap hold what the test
  // wrote there.
  void ExpectUntouched(std::size_t piece, std::uint32_t wrong) const {
    EXPECT_TRUE(Holds(pieces.at(piece), kSize, Fill(piece))) << "piece " << piece << ", " << wrong;
    EXPECT_TRUE(Holds(memory.data() + kHeapBytes, kHeapBytes, kPast)) << wrong;
  }

  // Allocates everything that the heap still gives, and checks that none of it
  // shares a byte with piece `piece` or lies outside the heap.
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

// What two of the pieces take in the heap, as a record holds it.
constexpr auto kTwoPieces = static_cast<std::uint32_t>(2 * Cost(ThreePieces::kSize));

// Sizes that a piece's record could hold once something has overwritten it,
// each with the lowest bit clear, as in the record of a free piece: text, too
// small for a piece, not a whole number of units, larger than the heap, and
// sizes that a piece could have, but this one has not.
constexpr std::array<std::uint32_t, 10> kWrongFreeSizes = {0x6262'6262U, 0U,           8U,  12U,        44U,
                                                           0x7FFF'FFF8U, 0xFFFF'FFF8U, 16U, kTwoPieces, 2048U};

TEST(RegionHeap, DoesNotGrowAPieceIntoOneWhoseRecordWasOverwritten) {
  // The first piece runs four bytes past its end, over the second one's size.
  for (const std::uint32_t wrong : kWrongFreeSizes) {
    ThreePieces f;
    f.OverwriteSize(1, wrong);
    EXPECT_NE(f.heap.Resize(f.pieces[0], 60), f.pieces[0]) << wrong;
    f.ExpectUntouched(0, wrong);
    f.ExpectUntouched(1, wrong);
    f.ExpectUntouched(2, wrong);
    // It can still become smaller, where it is.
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
  // The second piece's record says that it is free, with a size that the piece
  // after it does not confirm.
  for (const std::uint32_t wrong : kWrongFreeSizes) {
    ThreePieces f;
    f.OverwriteSize(1, wrong);
    EXPECT_EQ(f.heap.Allocate(8), nullptr) << wrong;
    // Where the wrong size leads to the free space after the third piece, the
    // heap can still allocate that. LargestFree() counts nothing else.
    if (const std::size_t largest = f.heap.LargestFree(); largest != 0) {
      EXPECT_GT(static_cast<std::uint8_t*>(f.heap.Allocate(largest)), f.pieces[2]) << wrong;
    }
    f.ExpectNothingGivenTwice(1, wrong);
    f.ExpectUntouched(0, wrong);
    f.ExpectUntouched(2, wrong);
  }
}

TEST(RegionHeap, FreesAPieceWithoutThePieceBeforeItWhereItsRecordOfThatOneWasOverwritten) {
  // Something writes just before the third piece, over its record of the size
  // of the piece before it, while that piece is free. The sizes are those of
  // the two pieces before it together, ones that begin inside the first piece
  // or before the heap, and ones that no piece has. The first piece holds what
  // looks like the records of free pieces.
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
  // The first piece runs past its end, over the second one's size, which still
  // marks it in use. The piece after it records another size for it, so the
  // heap accepts neither size: it frees nothing, and moves nothing.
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
  // Three pieces in use, one after another from the start of the region. The
  // damage below leaves every piece's record consistent with its neighbors'
  // records, so only the heap's own counts can show it.
  HeapFixture fixture;
  ASSERT_NE(fixture.heap.Allocate(100), nullptr);
  void* second = fixture.heap.Allocate(100);
  ASSERT_NE(fixture.heap.Allocate(100), nullptr);
  ASSERT_TRUE(fixture.heap.IsConsistent());
  const std::size_t cost = Cost(100);

  // The first two pieces rewritten as one piece in use: the same bytes in use,
  // but one piece fewer.
  WriteHeader(fixture.memory, 0, 2 * cost, true, 0);
  WriteHeader(fixture.memory, 2 * cost, cost, true, 2 * cost);
  EXPECT_FALSE(fixture.heap.IsConsistent());
  WriteHeader(fixture.memory, 0, cost, true, 0);
  WriteHeader(fixture.memory, 2 * cost, cost, true, cost);
  ASSERT_TRUE(fixture.heap.IsConsistent());

  // The second piece freed, and then the first rewritten to cover it: as many
  // pieces in use as the heap counts, but more bytes.
  fixture.heap.Free(second);
  ASSERT_TRUE(fixture.heap.IsConsistent());
  WriteHeader(fixture.memory, 0, 2 * cost, true, 0);
  WriteHeader(fixture.memory, 2 * cost, cost, true, 2 * cost);
  EXPECT_FALSE(fixture.heap.IsConsistent());
}

// Thousands of requests of every kind in random order, checked against a
// separate list: every piece holds what the test last wrote into it until the
// test frees it, and the heap's records stay consistent.
TEST(RegionHeap, SurvivesALongRunOfRequestsOfEveryKind) {
  alignas(8) static std::array<std::uint8_t, 24'576> memory{};
  RegionHeap heap{memory};
  struct Piece {
    std::uint8_t* at;
    std::size_t size;
    std::uint8_t fill;
  };
  std::vector<Piece> pieces;
  std::mt19937 rng(20261113);  // NOLINT(bugprone-random-generator-seed): the same run every time.
  const auto below = [&rng](std::size_t limit) -> std::size_t { return rng() % limit; };
  const auto someSize = [&below]() -> std::size_t {
    switch (below(10)) {
      case 0:
        return below(4000);  // A buffer.
      case 1:
        return 0;
      default:
        return below(120);  // The small things a parser keeps.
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
  // The same kind of run, with a caller that makes mistakes: it frees and
  // resizes pieces that it freed long before, and frees places inside pieces it
  // still holds. The heap must count each mistake and change nothing.
  alignas(8) static std::array<std::uint8_t, 16'384> memory{};
  RegionHeap heap{memory};
  struct Piece {
    std::uint8_t* at;
    std::size_t size;
    std::uint8_t fill;
  };
  std::vector<Piece> pieces;
  std::vector<std::uint8_t*> givenBack;
  std::mt19937 rng(20261114);  // NOLINT(bugprone-random-generator-seed): the same run every time.
  const auto below = [&rng](std::size_t limit) -> std::size_t { return rng() % limit; };
  const auto inUse = [&pieces](const std::uint8_t* at) {
    return std::any_of(pieces.begin(), pieces.end(), [at](const Piece& piece) { return piece.at == at; });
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
      // A piece freed earlier. Its place may hold a piece in use again by now,
      // which would make this no mistake, so the test skips those.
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
      // Somewhere inside a piece that is in use.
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
// In a build with AddressSanitizer, nothing may touch memory that the heap has
// not allocated, so AddressSanitizer catches a library that runs off the end of
// its memory here, as it would on the general heap.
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
  // Once the piece grows again in place, those bytes belong to it again.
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
