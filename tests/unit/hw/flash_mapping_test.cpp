#include "esp32/flash_mapping.h"

#include <gtest/gtest.h>

#include <array>
#include <cstdint>

namespace {

using bn::hw::FlashMappingPool;
using ReleaseResult = FlashMappingPool::ReleaseResult;

TEST(FlashMapping, MapsAllStretchesAndReturnsTheTemporaryList) {
  FlashMappingPool pool;
  std::array<void*, FlashMappingPool::kMappings> records{};
  // Lists of six pages or fewer share the record slots. Longer lists use
  // the separate buffer, which must be available again on the next call.
  constexpr std::array<std::size_t, 5> kListSizes = {4, 20, 24, 28, FlashMappingPool::kListBytes};
  for (std::size_t i = 0; i < records.size(); ++i) {
    void* list = pool.Allocate(kListSizes[i % kListSizes.size()]);
    ASSERT_NE(list, nullptr);
    void* record = pool.Allocate(20);
    records[i] = record;
    ASSERT_NE(record, nullptr);
    EXPECT_NE(record, list);
    EXPECT_EQ(reinterpret_cast<std::uintptr_t>(record) % 8, 0U);
    EXPECT_EQ(pool.Release(list), ReleaseResult::kReleased);
  }
  EXPECT_EQ(pool.Stats().live, records.size());
  EXPECT_EQ(pool.Stats().peak, records.size() + 1);
  // A further mapping gets its list but cannot get a record. The ROM
  // returns the list on failure. Unmapping one record makes a retry fit.
  void* list = pool.Allocate(24);
  ASSERT_NE(list, nullptr);
  EXPECT_EQ(pool.Allocate(20), nullptr);
  EXPECT_EQ(pool.Stats().refused, 1U);
  EXPECT_EQ(pool.Release(list), ReleaseResult::kReleased);
  EXPECT_EQ(pool.Release(records[3]), ReleaseResult::kReleased);
  list = pool.Allocate(8);
  ASSERT_NE(list, nullptr);
  records[3] = pool.Allocate(20);
  ASSERT_NE(records[3], nullptr);
  EXPECT_NE(list, records[3]);
  EXPECT_EQ(pool.Release(list), ReleaseResult::kReleased);
  for (void* record : records) {
    EXPECT_EQ(pool.Release(record), ReleaseResult::kReleased);
  }
  EXPECT_EQ(pool.Stats().refused, 1U);
  EXPECT_EQ(pool.Stats().live, 0U);
}

TEST(FlashMapping, BoundsPageListsAndRecognizesEarlierHeapRecords) {
  FlashMappingPool pool;
  int earlier = 0;
  EXPECT_EQ(pool.Release(&earlier), ReleaseResult::kOutside);
  EXPECT_EQ(pool.Release(nullptr), ReleaseResult::kInvalid);
  void* list = pool.Allocate(FlashMappingPool::kListBytes);
  ASSERT_NE(list, nullptr);
  EXPECT_EQ(pool.Allocate(28), nullptr);
  EXPECT_EQ(pool.Allocate(0), nullptr);
  EXPECT_EQ(pool.Allocate(FlashMappingPool::kListBytes + 1), nullptr);
  EXPECT_EQ(pool.Stats().largest, FlashMappingPool::kListBytes + 1);
  EXPECT_EQ(pool.Stats().refused, 3U);
  EXPECT_EQ(pool.Release(list), ReleaseResult::kReleased);
  EXPECT_EQ(pool.Allocate(28), list);
  EXPECT_EQ(pool.Release(list), ReleaseResult::kReleased);
}

TEST(FlashMapping, RejectsInteriorPointersAndRepeatedReleasesWithoutChangingLiveSlots) {
  FlashMappingPool pool;
  auto* record = static_cast<std::uint8_t*>(pool.Allocate(20));
  auto* list = static_cast<std::uint8_t*>(pool.Allocate(28));
  ASSERT_NE(record, nullptr);
  ASSERT_NE(list, nullptr);
  EXPECT_EQ(pool.Release(record + 8), ReleaseResult::kInvalid);
  EXPECT_EQ(pool.Release(list + 1), ReleaseResult::kInvalid);
  EXPECT_EQ(pool.Stats().live, 2U);
  void* other = pool.Allocate(20);
  ASSERT_NE(other, nullptr);
  EXPECT_NE(other, record);
  EXPECT_EQ(pool.Allocate(28), nullptr);
  EXPECT_EQ(pool.Release(other), ReleaseResult::kReleased);
  EXPECT_EQ(pool.Release(record), ReleaseResult::kReleased);
  EXPECT_EQ(pool.Release(list), ReleaseResult::kReleased);
  EXPECT_EQ(pool.Release(record), ReleaseResult::kInvalid);
  EXPECT_EQ(pool.Release(list), ReleaseResult::kInvalid);
  EXPECT_EQ(pool.Stats().live, 0U);
}

}  // namespace
