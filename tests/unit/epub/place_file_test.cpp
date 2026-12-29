#include "epub/place_file.h"

#include <gtest/gtest.h>
#include <zlib.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <string>
#include <utility>
#include <vector>

#include "bundle_builder.h"
#include "core/block_file.h"
#include "core/storage.h"
#include "epub/bundle.h"
#include "epub/segment.h"
#include "storage_fakes.h"

namespace {

using bn::core::StorageStatus;
using bn::epub::BundleBook;
using bn::epub::PlaceFile;
using bn::epub::PlaceInChapter;
using bn::epub::PlaceStatus;
using bn::epub::SavedPlace;
using bn::epub::SegmentPlace;
using bn::test::FakeStorage;
using Bytes = FakeStorage::Bytes;

const char* const kPath = "/places/book";

// Read numbers from a file's bytes at the offsets that the format assigns them,
// without any of the code under test; and zlib's CRC-32.
std::uint32_t U16(const Bytes& bytes, std::size_t at) { return bytes.at(at) | (std::uint32_t{bytes.at(at + 1)} << 8U); }
std::uint32_t U32(const Bytes& bytes, std::size_t at) { return U16(bytes, at) | (U16(bytes, at + 2) << 16U); }
std::uint32_t Crc(const Bytes& bytes, std::size_t from, std::size_t to) {
  return static_cast<std::uint32_t>(crc32(0, bytes.data() + from, static_cast<uInt>(to - from)));
}

SavedPlace Place(std::uint32_t chapter, std::uint32_t block, std::uint32_t into, std::uint32_t source) {
  return SavedPlace{.epubBytes = 123456,
                    .epubModified = 0x5A2B1C3D,
                    .epubDirectoryChecksum = 0xCAFEF00D,
                    .textRules = 7,
                    .chapter = chapter,
                    .block = block,
                    .into = into,
                    .source = source};
}

struct PlaceFixture {
  PlaceFixture() {
    EXPECT_EQ(storage.Start(), StorageStatus::kOk);
    EXPECT_EQ(storage.MakeDirectory("/places"), StorageStatus::kOk);
  }
  std::expected<SavedPlace, PlaceStatus> Read() { return file.Read(kPath); }
  PlaceStatus Write(const SavedPlace& place) { return file.Write(kPath, place); }
  // The bytes that are safely on the card; and those bytes, or none if there is
  // no file.
  const Bytes& OnCard() const { return storage.entries.at(kPath).durable; }
  Bytes OnCardOr() const { return storage.Has(kPath) ? OnCard() : Bytes(); }

  FakeStorage storage;
  PlaceFile file{storage};
};

// Checks a slot against the format, one field at a time.
void ExpectSlot(const Bytes& bytes, std::size_t slot, const SavedPlace& place, std::uint32_t sequence) {
  const std::size_t at = slot * 512;
  ASSERT_GE(bytes.size(), at + 512);
  EXPECT_EQ(
      std::string(bytes.begin() + static_cast<std::ptrdiff_t>(at), bytes.begin() + static_cast<std::ptrdiff_t>(at + 4)),
      "BNPL");
  EXPECT_EQ(U16(bytes, at + 4), 1U);  // The version of the format.
  EXPECT_EQ(U16(bytes, at + 6), place.textRules);
  EXPECT_EQ(U32(bytes, at + 8), sequence);
  EXPECT_EQ(U32(bytes, at + 12), place.epubBytes);
  EXPECT_EQ(U32(bytes, at + 16), place.epubModified);
  EXPECT_EQ(U32(bytes, at + 20), place.epubDirectoryChecksum);
  EXPECT_EQ(U32(bytes, at + 24), place.chapter);
  EXPECT_EQ(U32(bytes, at + 28), place.block);
  EXPECT_EQ(U32(bytes, at + 32), place.into);
  EXPECT_EQ(U32(bytes, at + 36), place.source);
  for (std::size_t i = at + 40; i < at + 508; ++i) {
    ASSERT_EQ(bytes[i], 0) << "byte " << i;
  }
  EXPECT_EQ(U32(bytes, at + 508), Crc(bytes, at, at + 508));
}

TEST(PlaceFile, ReturnsNoneWhereNoPlaceWasSaved) {
  PlaceFixture fixture;
  EXPECT_EQ(fixture.Read(), std::unexpected(PlaceStatus::kNone));

  // A file cut short before its first slot was whole, and a file of other
  // bytes, count as no file.
  fixture.storage.Put(kPath, Bytes(300, 0xAB));
  EXPECT_EQ(fixture.Read(), std::unexpected(PlaceStatus::kNone));
  fixture.storage.Put(kPath, Bytes(1024, 0));
  EXPECT_EQ(fixture.Read(), std::unexpected(PlaceStatus::kNone));
  fixture.storage.Put(kPath, Bytes());
  EXPECT_EQ(fixture.Read(), std::unexpected(PlaceStatus::kNone));
  EXPECT_EQ(fixture.storage.OpenCount(), 0);
}

TEST(PlaceFile, SavesTheFirstPlaceInTheFirstSlotOfANewFile) {
  PlaceFixture fixture;
  const SavedPlace place = Place(4, 17, 260, 9876);
  ASSERT_EQ(fixture.Write(place), PlaceStatus::kOk);
  // One sector written at the file's start, and synced.
  ASSERT_EQ(fixture.storage.written.size(), 1U);
  EXPECT_EQ(fixture.storage.written[0].offset, 0U);
  EXPECT_EQ(fixture.storage.written[0].size, 512U);
  EXPECT_EQ(fixture.storage.syncs, 1);
  ASSERT_EQ(fixture.OnCard().size(), 512U);
  ExpectSlot(fixture.OnCard(), 0, place, 1);

  EXPECT_EQ(fixture.Read(), place);
  EXPECT_EQ(fixture.storage.OpenCount(), 0);
}

TEST(PlaceFile, SavesEachPlaceOverTheSlotThatIsNotTheNewerWithTheNextSequenceNumber) {
  PlaceFixture fixture;
  const std::array<SavedPlace, 4> places = {Place(0, 0, 0, 0), Place(0, 3, 40, 300), Place(2, 1, 0, 100),
                                            Place(2, 9, 512, 1700)};
  for (std::size_t i = 0; i < places.size(); ++i) {
    const Bytes before = fixture.OnCardOr();
    fixture.storage.written.clear();
    ASSERT_EQ(fixture.Write(places[i]), PlaceStatus::kOk) << i;
    const std::size_t slot = i % 2;
    ASSERT_EQ(fixture.storage.written.size(), 1U) << i;
    EXPECT_EQ(fixture.storage.written[0].offset, slot * 512) << i;
    ExpectSlot(fixture.OnCard(), slot, places[i], static_cast<std::uint32_t>(i + 1));
    // The other slot is unchanged.
    if (i > 0) {
      const std::size_t other = 1 - slot;
      EXPECT_EQ(Bytes(fixture.OnCard().begin() + static_cast<std::ptrdiff_t>(other * 512),
                      fixture.OnCard().begin() + static_cast<std::ptrdiff_t>(other * 512 + 512)),
                Bytes(before.begin() + static_cast<std::ptrdiff_t>(other * 512),
                      before.begin() + static_cast<std::ptrdiff_t>(other * 512 + 512)))
          << i;
    }
    EXPECT_EQ(fixture.Read(), places[i]) << i;
  }
  EXPECT_EQ(fixture.OnCard().size(), 1024U);
}

TEST(PlaceFile, ReadsTheNewerOfTheWholeSlots) {
  PlaceFixture fixture;
  ASSERT_EQ(fixture.Write(Place(1, 1, 1, 100)), PlaceStatus::kOk);
  ASSERT_EQ(fixture.Write(Place(2, 2, 2, 200)), PlaceStatus::kOk);
  const Bytes both = fixture.OnCard();

  // Whichever byte of the newer slot differs from what was written, `PlaceFile`
  // reads the older slot; and it saves the next place over the newer slot,
  // which is the one that is not whole.
  for (const std::size_t spoilt : {std::size_t{512}, std::size_t{512 + 4}, std::size_t{512 + 24},
                                   std::size_t{512 + 100}, std::size_t{512 + 509}}) {
    Bytes bytes = both;
    bytes[spoilt] ^= 0x01U;
    fixture.storage.Put(kPath, bytes);
    EXPECT_EQ(fixture.Read(), Place(1, 1, 1, 100)) << spoilt;
  }
  ASSERT_EQ(fixture.Write(Place(3, 3, 3, 300)), PlaceStatus::kOk);
  ExpectSlot(fixture.OnCard(), 1, Place(3, 3, 3, 300), 2);
  ExpectSlot(fixture.OnCard(), 0, Place(1, 1, 1, 100), 1);

  // `PlaceFile` does not read a slot of another version of the format.
  Bytes bytes = both;
  bytes[512 + 4] = 2;
  const std::uint32_t checksum = Crc(bytes, 512, 1020);
  for (std::size_t i = 0; i < 4; ++i) {
    bytes[1020 + i] = static_cast<std::uint8_t>(checksum >> (8U * i));
  }
  fixture.storage.Put(kPath, bytes);
  EXPECT_EQ(fixture.Read(), Place(1, 1, 1, 100));

  // When the second slot is the newer by its number, `PlaceFile` reads it,
  // wherever it lies in the file.
  fixture.storage.Put(kPath, both);
  EXPECT_EQ(fixture.Read(), Place(2, 2, 2, 200));
}

TEST(PlaceFile, WrapsTheSequenceNumberPastItsLargestValue) {
  PlaceFixture fixture;
  Bytes last(512);
  bn::epub::StorePlaceSlot(Place(1, 1, 1, 100), 0xFFFFFFFF, std::span<std::uint8_t, 512>(last));
  fixture.storage.Put(kPath, last);
  ASSERT_EQ(fixture.Write(Place(2, 2, 2, 200)), PlaceStatus::kOk);
  ExpectSlot(fixture.OnCard(), 1, Place(2, 2, 2, 200), 0);
  EXPECT_EQ(fixture.Read(), Place(2, 2, 2, 200));
  ASSERT_EQ(fixture.Write(Place(3, 3, 3, 300)), PlaceStatus::kOk);
  ExpectSlot(fixture.OnCard(), 0, Place(3, 3, 3, 300), 1);
  EXPECT_EQ(fixture.Read(), Place(3, 3, 3, 300));

  // Two slots whose numbers are half the number range apart: neither is later,
  // and `PlaceFile` reads the first.
  Bytes apart(1024);
  bn::epub::StorePlaceSlot(Place(4, 4, 4, 400), 5, std::span<std::uint8_t, 512>(apart.data(), 512));
  bn::epub::StorePlaceSlot(Place(5, 5, 5, 500), 0x80000005, std::span<std::uint8_t, 512>(apart.data() + 512, 512));
  fixture.storage.Put(kPath, apart);
  EXPECT_EQ(fixture.Read(), Place(4, 4, 4, 400));
}

TEST(PlaceFile, LosesOnlyThePlaceBeingSavedWhenThePowerFails) {
  struct Torn {
    std::size_t bytes;
    bool spoils;
  };
  const std::array<Torn, 5> torn = {{{0, false}, {1, false}, {511, false}, {0, true}, {100, true}}};
  int runs = 0;
  for (const FakeStorage::Unsynced unsynced : {FakeStorage::Unsynced::kLost, FakeStorage::Unsynced::kKept,
                                               FakeStorage::Unsynced::kInPlace, FakeStorage::Unsynced::kLastOnly}) {
    // The power fails while `PlaceFile` saves the third place: at its write, or
    // at its sync. `PlaceFile` then reads the second place, or the third if it
    // reached the card.
    for (int after = 0; after < 2; ++after) {
      for (const Torn& tear : torn) {
        const std::string what = "unsynced " + std::to_string(int{std::to_underlying(unsynced)}) + ", after " +
                                 std::to_string(after) + ", torn " + std::to_string(tear.bytes) +
                                 (tear.spoils ? " and spoiling" : "");
        PlaceFixture fixture;
        ASSERT_EQ(fixture.Write(Place(1, 1, 1, 100)), PlaceStatus::kOk);
        ASSERT_EQ(fixture.Write(Place(2, 2, 2, 200)), PlaceStatus::kOk);
        fixture.storage.changesUntilPowerOff = after;
        fixture.storage.unsynced = unsynced;
        fixture.storage.tornBytes = tear.bytes;
        fixture.storage.tornSpoilsSectors = tear.spoils;
        EXPECT_EQ(fixture.Write(Place(3, 3, 3, 300)), PlaceStatus::kStoreFailed) << what;
        ASSERT_FALSE(fixture.storage.powered) << what;
        fixture.storage.PowerOn();
        ASSERT_EQ(fixture.storage.Start(), StorageStatus::kOk);
        const std::expected<SavedPlace, PlaceStatus> read = fixture.Read();
        ASSERT_TRUE(read.has_value()) << what;
        EXPECT_TRUE(*read == Place(2, 2, 2, 200) || *read == Place(3, 3, 3, 300)) << what;
        // The second place's slot is whole whatever happened.
        ExpectSlot(fixture.OnCard(), 1, Place(2, 2, 2, 200), 2);
        ++runs;
      }
    }
  }
  EXPECT_EQ(runs, 40);
}

TEST(PlaceFile, ReportsStorageFailures) {
  {
    PlaceFixture fixture;
    ASSERT_EQ(fixture.Write(Place(1, 1, 1, 100)), PlaceStatus::kOk);
    fixture.storage.failReads = true;
    EXPECT_EQ(fixture.Read(), std::unexpected(PlaceStatus::kStoreFailed));
    EXPECT_EQ(fixture.file.Write(kPath, Place(2, 2, 2, 200)), PlaceStatus::kStoreFailed);
    EXPECT_EQ(fixture.storage.OpenCount(), 0);
  }
  {
    PlaceFixture fixture;
    fixture.storage.failWrites = StorageStatus::kNoSpace;
    EXPECT_EQ(fixture.Write(Place(1, 1, 1, 100)), PlaceStatus::kStoreFailed);
    EXPECT_EQ(fixture.file.StoreStatus(), StorageStatus::kNoSpace);
    EXPECT_EQ(fixture.storage.OpenCount(), 0);
  }
  {
    PlaceFixture fixture;
    fixture.storage.failSyncs = true;
    EXPECT_EQ(fixture.Write(Place(1, 1, 1, 100)), PlaceStatus::kStoreFailed);
    EXPECT_EQ(fixture.storage.OpenCount(), 0);
  }
  {
    // The directory that the file belongs in does not exist.
    PlaceFixture fixture;
    EXPECT_EQ(fixture.file.Write("/nowhere/book", Place(1, 1, 1, 100)), PlaceStatus::kStoreFailed);
    EXPECT_EQ(fixture.file.StoreStatus(), StorageStatus::kNotFound);
    EXPECT_EQ(fixture.file.Read("/nowhere/book"), std::unexpected(PlaceStatus::kNone));
  }
}

TEST(PlaceFile, RewritesTheFirstSlotOfAFileThatWasCutShort) {
  PlaceFixture fixture;
  fixture.storage.Put(kPath, Bytes(200, 0x5C));
  ASSERT_EQ(fixture.Write(Place(5, 6, 7, 800)), PlaceStatus::kOk);
  ASSERT_EQ(fixture.OnCard().size(), 512U);
  ExpectSlot(fixture.OnCard(), 0, Place(5, 6, 7, 800), 1);
}

TEST(SavedPlace, MatchesABundleOfTheEpubItWasSavedFromUnderAnyTextRules) {
  BundleBook book;
  book.epubBytes = 123456;
  book.epubModified = 0x5A2B1C3D;
  book.epubDirectoryChecksum = 0xCAFEF00D;
  book.textRules = 9;
  SavedPlace place;
  bn::epub::PlaceTheBook(book, place);
  EXPECT_EQ(place.epubBytes, 123456U);
  EXPECT_EQ(place.epubModified, 0x5A2B1C3DU);
  EXPECT_EQ(place.epubDirectoryChecksum, 0xCAFEF00DU);
  EXPECT_EQ(place.textRules, 9);
  EXPECT_TRUE(bn::epub::PlaceIsOf(place, book));
  place.textRules = 3;
  EXPECT_TRUE(bn::epub::PlaceIsOf(place, book));
  for (int field = 0; field < 2; ++field) {
    BundleBook other = book;
    (field == 0 ? other.epubBytes : other.epubDirectoryChecksum) += 1;
    EXPECT_FALSE(bn::epub::PlaceIsOf(place, other)) << field;
  }
  // The same EPUB written at another time, or a bundle of it made on a device
  // rather than on a computer.
  BundleBook copied = book;
  copied.epubModified += 510;
  EXPECT_TRUE(bn::epub::PlaceIsOf(place, copied));
}

TEST(SavedPlace, IsUsedUnchangedUnderItsOwnTextRules) {
  EXPECT_EQ(bn::epub::PlaceUnderItsRules(Place(0, 3, 40, 0), 10), (PlaceInChapter{.block = 3, .into = 40}));
  EXPECT_EQ(bn::epub::PlaceUnderItsRules(Place(0, 9, 40, 0), 10), (PlaceInChapter{.block = 9, .into = 40}));
  // A block that the chapter does not have: the chapter's last block.
  EXPECT_EQ(bn::epub::PlaceUnderItsRules(Place(0, 10, 40, 0), 10), (PlaceInChapter{.block = 9, .into = 40}));
  EXPECT_EQ(bn::epub::PlaceUnderItsRules(Place(0, 0xFFFFFFFF, 1, 0), 10), (PlaceInChapter{.block = 9, .into = 1}));
  EXPECT_EQ(bn::epub::PlaceUnderItsRules(Place(0, 3, 40, 0), 0), (PlaceInChapter{}));
}

// A chapter whose blocks began at the source positions that the test passes, in
// a bundle written for it, and the place that a search for a source finds.
struct SourceFixture {
  explicit SourceFixture(const std::vector<std::uint32_t>& sources) {
    EXPECT_EQ(storage.Start(), StorageStatus::kOk);
    bn::test::BookChapter chapter;
    for (const std::uint32_t source : sources) {
      bn::test::BookBlock block = bn::test::BookParagraph("some words of it");
      block.source = source;
      chapter.blocks.push_back(block);
    }
    EXPECT_TRUE(bn::test::WriteBundle(storage, "/book", {chapter}));
    EXPECT_EQ(file.Open(storage, "/book", bn::core::OpenMode::kRead), StorageStatus::kOk);
    EXPECT_EQ(bundle.Open(file), bn::epub::BundleStatus::kOk);
    const std::expected<bn::epub::BundleChapter, bn::epub::BundleStatus> record = bundle.ReadChapter(0);
    EXPECT_TRUE(record.has_value());
    EXPECT_EQ(reader.Open(file, record.value_or(bn::epub::BundleChapter{})), bn::epub::SegmentStatus::kOk);
  }
  PlaceInChapter Find(std::uint32_t source, std::uint32_t into) {
    EXPECT_EQ(reader.FindSource(source), bn::epub::SegmentStatus::kOk);
    return bn::epub::PlaceFromSource(Place(0, 0, into, source), reader.Place(), reader.Blocks());
  }

  FakeStorage storage;
  std::array<std::uint8_t, 4096> buffer{};
  bn::core::BlockFile file{buffer};
  alignas(4) std::array<std::uint8_t, bn::epub::kBundlePageBytes> bundlePage{};
  bn::epub::Bundle bundle{bundlePage};
  alignas(4) std::array<std::uint8_t, bn::epub::kBundlePageBytes> readerPage{};
  bn::epub::SegmentReader reader{readerPage};
};

TEST(SavedPlace, IsFoundByItsSourceUnderOtherRules) {
  SourceFixture fixture({100, 200, 350, 350, 500});
  // The block that began there, the same distance into it.
  EXPECT_EQ(fixture.Find(200, 7), (PlaceInChapter{.block = 1, .into = 7}));
  EXPECT_EQ(fixture.Find(100, 0), (PlaceInChapter{.block = 0, .into = 0}));
  // Where two blocks began at the same place, the later of them: a block is
  // identified only by where it began.
  EXPECT_EQ(fixture.Find(350, 3), (PlaceInChapter{.block = 3, .into = 3}));
  // Where no block begins there now, the first block after it, from its start.
  EXPECT_EQ(fixture.Find(250, 9), (PlaceInChapter{.block = 2, .into = 0}));
  // After the last block's beginning: the chapter's end.
  EXPECT_EQ(fixture.Find(900, 9), (PlaceInChapter{.block = 5, .into = 0}));
  // Before the first block's: the chapter's start.
  EXPECT_EQ(fixture.Find(50, 9), (PlaceInChapter{}));
}

TEST(SavedPlace, IsAtTheChaptersStartWhereNothingWasFound) {
  SegmentPlace nothing;
  EXPECT_EQ(bn::epub::PlaceFromSource(Place(0, 4, 4, 400), nothing, 10), (PlaceInChapter{}));
  SegmentPlace found;
  found.found = true;
  found.block = 12;
  found.source = 400;
  // A block that the chapter does not have.
  EXPECT_EQ(bn::epub::PlaceFromSource(Place(0, 4, 4, 400), found, 10), (PlaceInChapter{}));
  EXPECT_EQ(bn::epub::PlaceFromSource(Place(0, 4, 4, 400), found, 0), (PlaceInChapter{}));
}

TEST(PlaceStatus, HasAName) {
  EXPECT_STREQ(bn::epub::PlaceStatusName(PlaceStatus::kOk), "ok");
  EXPECT_STREQ(bn::epub::PlaceStatusName(PlaceStatus::kNone), "none");
  EXPECT_STREQ(bn::epub::PlaceStatusName(PlaceStatus::kStoreFailed), "store failed");
}

}  // namespace
