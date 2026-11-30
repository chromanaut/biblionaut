#include "epub/place_file.h"

#include <gtest/gtest.h>
#include <zlib.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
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

// Numbers out of a file's bytes, by the places the format gives them, and
// nothing of the code that is being tested; and zlib's CRC-32.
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
  PlaceStatus Read(SavedPlace& place) { return file.Read(kPath, place); }
  PlaceStatus Write(const SavedPlace& place) { return file.Write(kPath, place); }
  // What is safely on the card; and that, or nothing if there is no file.
  const Bytes& OnCard() const { return storage.entries.at(kPath).durable; }
  Bytes OnCardOr() const { return storage.Has(kPath) ? OnCard() : Bytes(); }

  FakeStorage storage;
  PlaceFile file{storage};
};

// A slot, as the format has it, checked a field at a time.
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

TEST(PlaceFile, ReadsNothingWhereNoPlaceWasSaved) {
  PlaceFixture fixture;
  SavedPlace place = Place(1, 2, 3, 4);
  EXPECT_EQ(fixture.Read(place), PlaceStatus::kNone);
  EXPECT_EQ(place, Place(1, 2, 3, 4));  // Left as it was.

  // A file cut short before its first slot was whole, and one of other
  // bytes, are the same as none.
  fixture.storage.Put(kPath, Bytes(300, 0xAB));
  EXPECT_EQ(fixture.Read(place), PlaceStatus::kNone);
  fixture.storage.Put(kPath, Bytes(1024, 0));
  EXPECT_EQ(fixture.Read(place), PlaceStatus::kNone);
  fixture.storage.Put(kPath, Bytes());
  EXPECT_EQ(fixture.Read(place), PlaceStatus::kNone);
  EXPECT_EQ(fixture.storage.OpenCount(), 0);
}

TEST(PlaceFile, SavesTheFirstPlaceInTheFirstSlotOfAFileOfItsOwn) {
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

  SavedPlace read;
  ASSERT_EQ(fixture.Read(read), PlaceStatus::kOk);
  EXPECT_EQ(read, place);
  EXPECT_EQ(fixture.storage.OpenCount(), 0);
}

TEST(PlaceFile, SavesEachPlaceOverTheSlotThatIsNotTheNewerWithTheNextNumber) {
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
    // The other slot is as it was.
    if (i > 0) {
      const std::size_t other = 1 - slot;
      EXPECT_EQ(Bytes(fixture.OnCard().begin() + static_cast<std::ptrdiff_t>(other * 512),
                      fixture.OnCard().begin() + static_cast<std::ptrdiff_t>(other * 512 + 512)),
                Bytes(before.begin() + static_cast<std::ptrdiff_t>(other * 512),
                      before.begin() + static_cast<std::ptrdiff_t>(other * 512 + 512)))
          << i;
    }
    SavedPlace read;
    ASSERT_EQ(fixture.Read(read), PlaceStatus::kOk) << i;
    EXPECT_EQ(read, places[i]) << i;
  }
  EXPECT_EQ(fixture.OnCard().size(), 1024U);
}

TEST(PlaceFile, ReadsTheNewerSlotThatIsWhole) {
  PlaceFixture fixture;
  ASSERT_EQ(fixture.Write(Place(1, 1, 1, 100)), PlaceStatus::kOk);
  ASSERT_EQ(fixture.Write(Place(2, 2, 2, 200)), PlaceStatus::kOk);
  const Bytes both = fixture.OnCard();

  // Whatever of the newer is not what was written, the older is read; and
  // the next place is saved over the newer, which is the one not whole.
  for (const std::size_t spoilt : {std::size_t{512}, std::size_t{512 + 4}, std::size_t{512 + 24},
                                   std::size_t{512 + 100}, std::size_t{512 + 509}}) {
    Bytes bytes = both;
    bytes[spoilt] ^= 0x01U;
    fixture.storage.Put(kPath, bytes);
    SavedPlace read;
    ASSERT_EQ(fixture.Read(read), PlaceStatus::kOk) << spoilt;
    EXPECT_EQ(read, Place(1, 1, 1, 100)) << spoilt;
  }
  ASSERT_EQ(fixture.Write(Place(3, 3, 3, 300)), PlaceStatus::kOk);
  ExpectSlot(fixture.OnCard(), 1, Place(3, 3, 3, 300), 2);
  ExpectSlot(fixture.OnCard(), 0, Place(1, 1, 1, 100), 1);

  // A slot of another version of the format is not one this reads.
  Bytes bytes = both;
  bytes[512 + 4] = 2;
  const std::uint32_t checksum = Crc(bytes, 512, 1020);
  for (std::size_t i = 0; i < 4; ++i) {
    bytes[1020 + i] = static_cast<std::uint8_t>(checksum >> (8U * i));
  }
  fixture.storage.Put(kPath, bytes);
  SavedPlace read;
  ASSERT_EQ(fixture.Read(read), PlaceStatus::kOk);
  EXPECT_EQ(read, Place(1, 1, 1, 100));

  // With the second slot the newer by its number, it is read, wherever it is.
  fixture.storage.Put(kPath, both);
  ASSERT_EQ(fixture.Read(read), PlaceStatus::kOk);
  EXPECT_EQ(read, Place(2, 2, 2, 200));
}

TEST(PlaceFile, CountsOnPastTheLastNumberThereIs) {
  PlaceFixture fixture;
  Bytes last(512);
  bn::epub::StorePlaceSlot(Place(1, 1, 1, 100), 0xFFFFFFFF, std::span<std::uint8_t, 512>(last));
  fixture.storage.Put(kPath, last);
  ASSERT_EQ(fixture.Write(Place(2, 2, 2, 200)), PlaceStatus::kOk);
  ExpectSlot(fixture.OnCard(), 1, Place(2, 2, 2, 200), 0);
  SavedPlace read;
  ASSERT_EQ(fixture.Read(read), PlaceStatus::kOk);
  EXPECT_EQ(read, Place(2, 2, 2, 200));
  ASSERT_EQ(fixture.Write(Place(3, 3, 3, 300)), PlaceStatus::kOk);
  ExpectSlot(fixture.OnCard(), 0, Place(3, 3, 3, 300), 1);
  ASSERT_EQ(fixture.Read(read), PlaceStatus::kOk);
  EXPECT_EQ(read, Place(3, 3, 3, 300));

  // Two slots half the numbers apart: neither is later, and the first is
  // read.
  Bytes apart(1024);
  bn::epub::StorePlaceSlot(Place(4, 4, 4, 400), 5, std::span<std::uint8_t, 512>(apart.data(), 512));
  bn::epub::StorePlaceSlot(Place(5, 5, 5, 500), 0x80000005, std::span<std::uint8_t, 512>(apart.data() + 512, 512));
  fixture.storage.Put(kPath, apart);
  ASSERT_EQ(fixture.Read(read), PlaceStatus::kOk);
  EXPECT_EQ(read, Place(4, 4, 4, 400));
}

TEST(PlaceFile, LosesOnlyThePlaceBeingSavedWhenThePowerGoes) {
  struct Torn {
    std::size_t bytes;
    bool spoils;
  };
  const std::array<Torn, 5> torn = {{{0, false}, {1, false}, {511, false}, {0, true}, {100, true}}};
  int runs = 0;
  for (const FakeStorage::Unsynced unsynced : {FakeStorage::Unsynced::kLost, FakeStorage::Unsynced::kKept,
                                               FakeStorage::Unsynced::kInPlace, FakeStorage::Unsynced::kLastOnly}) {
    // The power goes while the third place is saved: at its write, or at
    // its sync; the second is then read, or the third if it got there.
    for (int after = 0; after < 2; ++after) {
      for (const Torn& tear : torn) {
        const std::string what = "unsynced " + std::to_string(static_cast<int>(unsynced)) + ", after " +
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
        SavedPlace read;
        ASSERT_EQ(fixture.Read(read), PlaceStatus::kOk) << what;
        EXPECT_TRUE(read == Place(2, 2, 2, 200) || read == Place(3, 3, 3, 300)) << what;
        // The slot the second is in is whole whatever happened.
        ExpectSlot(fixture.OnCard(), 1, Place(2, 2, 2, 200), 2);
        ++runs;
      }
    }
  }
  EXPECT_EQ(runs, 40);
}

TEST(PlaceFile, SaysWhenStorageFails) {
  {
    PlaceFixture fixture;
    ASSERT_EQ(fixture.Write(Place(1, 1, 1, 100)), PlaceStatus::kOk);
    fixture.storage.failReads = true;
    SavedPlace read;
    EXPECT_EQ(fixture.Read(read), PlaceStatus::kStoreFailed);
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
    // The directory it is to go in is not there.
    PlaceFixture fixture;
    EXPECT_EQ(fixture.file.Write("/nowhere/book", Place(1, 1, 1, 100)), PlaceStatus::kStoreFailed);
    EXPECT_EQ(fixture.file.StoreStatus(), StorageStatus::kNotFound);
    SavedPlace read;
    EXPECT_EQ(fixture.file.Read("/nowhere/book", read), PlaceStatus::kNone);
  }
}

TEST(PlaceFile, SavesItsFirstSlotAgainInAFileThatWasCutShort) {
  PlaceFixture fixture;
  fixture.storage.Put(kPath, Bytes(200, 0x5C));
  ASSERT_EQ(fixture.Write(Place(5, 6, 7, 800)), PlaceStatus::kOk);
  ASSERT_EQ(fixture.OnCard().size(), 512U);
  ExpectSlot(fixture.OnCard(), 0, Place(5, 6, 7, 800), 1);
}

TEST(SavedPlace, IsOfTheBookWhoseEpubItWasSavedFromUnderAnyTextRules) {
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
  for (int field = 0; field < 3; ++field) {
    BundleBook other = book;
    (field == 0 ? other.epubBytes : field == 1 ? other.epubModified : other.epubDirectoryChecksum) += 1;
    EXPECT_FALSE(bn::epub::PlaceIsOf(place, other)) << field;
  }
}

TEST(SavedPlace, IsTakenAsItIsUnderItsOwnRules) {
  EXPECT_EQ(bn::epub::PlaceUnderItsRules(Place(0, 3, 40, 0), 10), (PlaceInChapter{.block = 3, .into = 40}));
  EXPECT_EQ(bn::epub::PlaceUnderItsRules(Place(0, 9, 40, 0), 10), (PlaceInChapter{.block = 9, .into = 40}));
  // A block the chapter has not: its last.
  EXPECT_EQ(bn::epub::PlaceUnderItsRules(Place(0, 10, 40, 0), 10), (PlaceInChapter{.block = 9, .into = 40}));
  EXPECT_EQ(bn::epub::PlaceUnderItsRules(Place(0, 0xFFFFFFFF, 1, 0), 10), (PlaceInChapter{.block = 9, .into = 1}));
  EXPECT_EQ(bn::epub::PlaceUnderItsRules(Place(0, 3, 40, 0), 0), (PlaceInChapter{}));
}

// A chapter whose blocks began where in the source the test says, in a
// bundle written for it, and the place looking for a source finds there.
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
    bn::epub::BundleChapter record;
    EXPECT_EQ(bundle.ReadChapter(0, record), bn::epub::BundleStatus::kOk);
    EXPECT_EQ(reader.Open(file, record), bn::epub::SegmentStatus::kOk);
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
  // The block that began there, so far into it.
  EXPECT_EQ(fixture.Find(200, 7), (PlaceInChapter{.block = 1, .into = 7}));
  EXPECT_EQ(fixture.Find(100, 0), (PlaceInChapter{.block = 0, .into = 0}));
  // Where two began at the same place, the later of them: a block is
  // known by where it began and no more.
  EXPECT_EQ(fixture.Find(350, 3), (PlaceInChapter{.block = 3, .into = 3}));
  // Where none began there now, the first after it, from its start.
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
  // A block the chapter has not.
  EXPECT_EQ(bn::epub::PlaceFromSource(Place(0, 4, 4, 400), found, 10), (PlaceInChapter{}));
  EXPECT_EQ(bn::epub::PlaceFromSource(Place(0, 4, 4, 400), found, 0), (PlaceInChapter{}));
}

TEST(PlaceStatus, HasAName) {
  EXPECT_STREQ(bn::epub::PlaceStatusName(PlaceStatus::kOk), "ok");
  EXPECT_STREQ(bn::epub::PlaceStatusName(PlaceStatus::kNone), "none");
  EXPECT_STREQ(bn::epub::PlaceStatusName(PlaceStatus::kStoreFailed), "store failed");
}

}  // namespace
