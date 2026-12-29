#include "core/byte_store.h"

#include <gtest/gtest.h>

#include <array>
#include <cstdint>

#include "core/byte_source.h"
#include "core/storage.h"
#include "storage_fakes.h"

namespace {

using bn::core::ByteStore;
using bn::core::FileByteStore;
using bn::core::MemoryByteStore;
using bn::test::FakeStorage;

TEST(MemoryByteStore, ReadsAnyPlaceInAnyOrder) {
  const std::array<std::uint8_t, 6> data{1, 2, 3, 4, 5, 6};
  MemoryByteStore store(data);
  std::array<std::uint8_t, 2> buffer{};

  EXPECT_EQ(store.ReadAt(4, buffer), 2);
  EXPECT_EQ(buffer, (std::array<std::uint8_t, 2>{5, 6}));
  EXPECT_EQ(store.ReadAt(0, buffer), 2);
  EXPECT_EQ(buffer, (std::array<std::uint8_t, 2>{1, 2}));
  EXPECT_EQ(store.ReadAt(0, buffer), 2) << "a second read of the same place";
  EXPECT_EQ(buffer, (std::array<std::uint8_t, 2>{1, 2}));
}

TEST(MemoryByteStore, ReadsFewerBytesOnlyWhereTheBytesEnd) {
  const std::array<std::uint8_t, 5> data{1, 2, 3, 4, 5};
  MemoryByteStore store(data);
  std::array<std::uint8_t, 4> buffer{};

  EXPECT_EQ(store.ReadAt(3, buffer), 2);
  EXPECT_EQ(buffer[0], 4);
  EXPECT_EQ(buffer[1], 5);
  EXPECT_EQ(store.ReadAt(5, buffer), 0);
  EXPECT_EQ(store.ReadAt(0xFFFFFFFF, buffer), 0);
  EXPECT_EQ(store.ReadAt(1, {}), 0);
}

TEST(FileByteStore, ReadsAFileAtAnyPlaceWithOneReadOfTheStorageEach) {
  FakeStorage storage;
  ASSERT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
  storage.Put("/a", {10, 11, 12, 13, 14, 15, 16});
  const bn::core::FileHandle file = storage.Open("/a", bn::core::OpenMode::kRead).value_or(bn::core::kNoFile);
  ASSERT_NE(file, bn::core::kNoFile);
  FileByteStore store(storage, file);
  std::array<std::uint8_t, 3> buffer{};

  EXPECT_EQ(store.ReadAt(4, buffer), 3);
  EXPECT_EQ(buffer, (std::array<std::uint8_t, 3>{14, 15, 16}));
  EXPECT_EQ(store.ReadAt(1, buffer), 3);
  EXPECT_EQ(buffer, (std::array<std::uint8_t, 3>{11, 12, 13}));
  EXPECT_EQ(store.ReadAt(6, buffer), 1);
  EXPECT_EQ(buffer[0], 16);
  EXPECT_EQ(store.ReadAt(7, buffer), 0);
  EXPECT_EQ(store.Reads(), 4U);
  EXPECT_EQ(store.BytesRead(), 7U);
  EXPECT_EQ(store.ReadAt(0, {}), 0) << "an empty read reads nothing from the storage";
  EXPECT_EQ(store.Reads(), 4U);
  storage.Close(file);
}

TEST(FileByteStore, ReportsAReadThatTheStorageFails) {
  FakeStorage storage;
  ASSERT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
  storage.Put("/a", {1, 2, 3});
  const bn::core::FileHandle file = storage.Open("/a", bn::core::OpenMode::kRead).value_or(bn::core::kNoFile);
  ASSERT_NE(file, bn::core::kNoFile);
  storage.Close(file);
  FileByteStore store(storage, file);
  std::array<std::uint8_t, 3> buffer{};
  EXPECT_EQ(store.ReadAt(0, buffer), ByteStore::kError);
  EXPECT_EQ(store.Reads(), 0U);
}

TEST(ByteStoreSource, ReadsAStoreFromItsStartToItsEnd) {
  const std::array<std::uint8_t, 5> data{1, 2, 3, 4, 5};
  MemoryByteStore store(data);
  bn::core::ByteStoreSource source;
  std::array<std::uint8_t, 3> buffer{};
  EXPECT_EQ(source.Read(buffer), bn::core::ByteSource::kError) << "before it has a store";

  source.Begin(store);
  EXPECT_EQ(source.Read(buffer), 3);
  EXPECT_EQ(buffer, (std::array<std::uint8_t, 3>{1, 2, 3}));
  EXPECT_EQ(source.Read(buffer), 2);
  EXPECT_EQ(buffer[1], 5);
  EXPECT_EQ(source.Read(buffer), 0);

  source.Begin(store);
  EXPECT_EQ(source.Read(buffer), 3) << "from the start again";
  EXPECT_EQ(buffer[0], 1);
}

}  // namespace
