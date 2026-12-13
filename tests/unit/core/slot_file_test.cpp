#include "core/slot_file.h"

#include <gtest/gtest.h>
#include <zlib.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>

#include "core/storage.h"
#include "storage_fakes.h"

// The slot file's mechanism, as every kind of record shares it. The place
// file's tests (epub/place_file_test.cpp) also cover it through the place
// file: each save, damaged slots, sequence numbers that wrap, a power loss at
// every change.

namespace {

using bn::core::SlotFile;
using bn::core::SlotKind;
using bn::core::SlotStatus;
using bn::core::StorageStatus;
using bn::test::FakeStorage;
using Bytes = FakeStorage::Bytes;
using SlotBytes = std::array<std::uint8_t, bn::core::kSlotBytes>;

const char* const kPath = "/record";
constexpr SlotKind kKind = {.magic = {'T', 'E', 'S', 'T'}, .version = 3};
constexpr SlotKind kOtherKind = {.magic = {'O', 'T', 'H', 'R'}, .version = 3};

std::uint32_t U16(const Bytes& bytes, std::size_t at) { return bytes.at(at) | (std::uint32_t{bytes.at(at + 1)} << 8U); }
std::uint32_t U32(const Bytes& bytes, std::size_t at) { return U16(bytes, at) | (U16(bytes, at + 2) << 16U); }
std::uint32_t Crc(const Bytes& bytes, std::size_t from, std::size_t to) {
  return static_cast<std::uint32_t>(crc32(0, bytes.data() + from, static_cast<uInt>(to - from)));
}

// A record whose bytes are all `fill`, outside the parts the slot file fills
// in.
SlotBytes Record(std::uint8_t fill) {
  SlotBytes slot{};
  slot.fill(fill);
  return slot;
}

struct SlotFixture {
  SlotFixture() { EXPECT_EQ(storage.Start(), StorageStatus::kOk); }
  const Bytes& OnCard() const { return storage.entries.at(kPath).durable; }

  FakeStorage storage;
  SlotFile file{storage, kKind};
};

TEST(SlotFile, SealsASlotWithItsKindVersionSequenceAndChecksumAroundTheRecord) {
  SlotFixture fixture;
  SlotBytes record = Record(0x5A);
  ASSERT_EQ(fixture.file.Write(kPath, record), SlotStatus::kOk);
  const Bytes& bytes = fixture.OnCard();
  ASSERT_EQ(bytes.size(), 512U);
  EXPECT_EQ(std::string(bytes.begin(), bytes.begin() + 4), "TEST");
  EXPECT_EQ(U16(bytes, 4), 3U);
  EXPECT_EQ(U16(bytes, 6), 0x5A5AU);  // The record's.
  EXPECT_EQ(U32(bytes, 8), 1U);
  for (std::size_t i = 12; i < 508; ++i) {
    ASSERT_EQ(bytes[i], 0x5A) << "byte " << i;
  }
  EXPECT_EQ(U32(bytes, 508), Crc(bytes, 0, 508));
  // Write() sealed the caller's slot as it wrote it.
  EXPECT_EQ(Bytes(record.begin(), record.end()), bytes);
}

TEST(SlotFile, ReadsTheNewerSlotWhicheverItIsAndEachSlotOnce) {
  SlotFixture fixture;
  SlotBytes first = Record(1);
  SlotBytes second = Record(2);
  ASSERT_EQ(fixture.file.Write(kPath, first), SlotStatus::kOk);
  ASSERT_EQ(fixture.file.Write(kPath, second), SlotStatus::kOk);
  SlotBytes read{};
  fixture.storage.reads.clear();
  ASSERT_EQ(fixture.file.Read(kPath, read), SlotStatus::kOk);
  EXPECT_EQ(read, second);
  EXPECT_EQ(fixture.storage.reads.size(), 2U);

  // The third goes over the first slot, which is then the newer.
  SlotBytes third = Record(3);
  ASSERT_EQ(fixture.file.Write(kPath, third), SlotStatus::kOk);
  fixture.storage.reads.clear();
  ASSERT_EQ(fixture.file.Read(kPath, read), SlotStatus::kOk);
  EXPECT_EQ(read, third);
  EXPECT_EQ(fixture.storage.reads.size(), 2U);
  EXPECT_EQ(fixture.storage.OpenCount(), 0);
}

TEST(SlotFile, ReadsNoSlotOfAnotherKindOrVersion) {
  SlotFixture fixture;
  SlotBytes record = Record(7);
  ASSERT_EQ(fixture.file.Write(kPath, record), SlotStatus::kOk);
  SlotBytes read{};
  SlotFile other(fixture.storage, kOtherKind);
  EXPECT_EQ(other.Read(kPath, read), SlotStatus::kNone);
  SlotFile newer(fixture.storage, {.magic = kKind.magic, .version = 4});
  EXPECT_EQ(newer.Read(kPath, read), SlotStatus::kNone);

  // A slot of another kind is no newer slot: the next save of this kind
  // goes in the first slot, with the first sequence number.
  SlotBytes theirs = Record(8);
  ASSERT_EQ(other.Write(kPath, theirs), SlotStatus::kOk);
  std::uint32_t sequence = 0;
  EXPECT_FALSE(bn::core::SlotIsWhole(kKind, std::span<const std::uint8_t, 512>(theirs), sequence));
  EXPECT_TRUE(bn::core::SlotIsWhole(kOtherKind, std::span<const std::uint8_t, 512>(theirs), sequence));
  EXPECT_EQ(sequence, 1U);
}

TEST(SlotFile, ReportsHowStorageFailed) {
  SlotFixture fixture;
  SlotBytes record = Record(9);
  fixture.storage.failCreates = StorageStatus::kNoSpace;
  EXPECT_EQ(fixture.file.Write(kPath, record), SlotStatus::kStoreFailed);
  EXPECT_EQ(fixture.file.StoreStatus(), StorageStatus::kNoSpace);
  fixture.storage.failCreates = StorageStatus::kOk;
  ASSERT_EQ(fixture.file.Write(kPath, record), SlotStatus::kOk);
  EXPECT_EQ(fixture.file.StoreStatus(), StorageStatus::kOk);
  fixture.storage.failReads = true;
  SlotBytes read{};
  EXPECT_EQ(fixture.file.Read(kPath, read), SlotStatus::kStoreFailed);
  EXPECT_EQ(fixture.storage.OpenCount(), 0);
  EXPECT_STREQ(bn::core::SlotStatusName(SlotStatus::kStoreFailed), "store failed");
}

}  // namespace
