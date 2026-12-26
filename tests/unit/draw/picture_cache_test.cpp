#include "draw/picture_cache.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "core/checksum.h"
#include "storage_fakes.h"

namespace {

using bn::draw::PictureCache;
using bn::draw::PictureCacheStatus;
using bn::draw::PictureKey;
using bn::draw::PictureSize;
using bn::test::FakeStorage;
using Bytes = std::vector<std::uint8_t>;

constexpr std::string_view kPath = "/.pictures/book";
constexpr std::uint64_t kOwner = 0x1122334455667788;
constexpr std::size_t kSector = PictureCache::kSectorBytes;
// Where the first picture begins in a file with the fewest lists: after its
// header and a sector of lists.
constexpr std::uint32_t kFirst = 2 * kSector;

PictureKey Key() {
  return {.source = PictureKey::PathHash("/drawings/a.svg"),
          .sourceSize = 1234,
          .sourceModified = 56,
          .width = 13,
          .height = 5,
          .levels = 2,
          .turn = 1,
          .list = 3};
}

// The same picture at another size, which the cache keeps in the same list.
PictureKey Sized(std::uint16_t height) {
  PictureKey key = Key();
  key.height = height;
  return key;
}

// Another picture, of the list `list`.
PictureKey Numbered(std::uint16_t list) {
  PictureKey key = Key();
  key.source += list;
  key.list = list;
  return key;
}

// A cache, and the memory that it gathers rows in: two sectors unless the test
// passes another size.
struct Gathering {
  explicit Gathering(FakeStorage& storage, std::size_t bytes = 2 * kSector,
                     std::uint32_t mostBytes = PictureCache::kMostFileBytes)
      : buffer(bytes), cache(storage, mostBytes) {
    cache.GatherIn(buffer);
    cache.Use(kPath, 10, kOwner);
  }
  Bytes buffer;
  PictureCache cache;
};

// Rows for `key`, with bytes that vary from one to the next.
Bytes RowsFor(const PictureKey& key, std::uint8_t seed = 0) {
  Bytes rows(PictureCache::RowBytesFor(key) * key.height);
  for (std::size_t at = 0; at < rows.size(); ++at) {
    rows[at] = static_cast<std::uint8_t>((at * 37) + seed);
  }
  return rows;
}

// Stores `rows` as the picture of `key`, one row at a time.
void Keep(PictureCache& cache, const PictureKey& key, const Bytes& rows, std::span<const std::uint32_t> keep = {},
          bool listed = true, PictureSize original = {}) {
  ASSERT_EQ(cache.BeginWrite(key, keep, original), PictureCacheStatus::kOk);
  const std::size_t rowBytes = PictureCache::RowBytesFor(key);
  for (std::size_t at = 0; at < rows.size(); at += rowBytes) {
    ASSERT_EQ(cache.WriteRows(std::span(rows).subspan(at, rowBytes)), PictureCacheStatus::kOk);
  }
  ASSERT_EQ(cache.FinishWrite(listed), PictureCacheStatus::kOk);
}

// Reads on, `rowsAtATime` rows in a call, after a call that returned `status`.
// Returns the last status, and leaves the rows read until then in `rows`.
PictureCacheStatus ReadOn(PictureCache& cache, const PictureKey& key, PictureCacheStatus status, Bytes& rows,
                          std::size_t rowsAtATime = 1) {
  rows.clear();
  const std::size_t rowBytes = PictureCache::RowBytesFor(key);
  while (status == PictureCacheStatus::kOk && cache.Rows() < key.height) {
    const std::size_t count = std::min<std::size_t>(rowsAtATime, key.height - cache.Rows());
    Bytes piece(count * rowBytes);
    status = cache.ReadRows(piece);
    if (status == PictureCacheStatus::kOk) {
      rows.insert(rows.end(), piece.begin(), piece.end());
    }
  }
  return status;
}

// Finds the picture of `key`, and reads it from its first row.
PictureCacheStatus ReadBack(PictureCache& cache, const PictureKey& key, Bytes& rows, std::size_t rowsAtATime = 2) {
  return ReadOn(cache, key, cache.BeginRead(key), rows, rowsAtATime);
}

// Reads the picture of `key` from where `mark` stands.
PictureCacheStatus ReadFrom(PictureCache& cache, const PictureKey& key, const PictureCache::Mark& mark, Bytes& rows) {
  return ReadOn(cache, key, cache.Resume(key, mark, 0), rows);
}

// Returns whether the picture of `key` can be read from the cache.
bool There(PictureCache& cache, const PictureKey& key) {
  Bytes read;
  return ReadBack(cache, key, read) == PictureCacheStatus::kOk;
}

// The bytes of the cache's file on the card.
Bytes& File(FakeStorage& storage) { return storage.entries.at(std::string(kPath)).data; }

std::uint32_t Get32(const Bytes& bytes, std::size_t at) {
  return bytes[at] | (std::uint32_t{bytes[at + 1]} << 8U) | (std::uint32_t{bytes[at + 2]} << 16U) |
         (std::uint32_t{bytes[at + 3]} << 24U);
}

void Put32(Bytes& bytes, std::size_t at, std::uint32_t value) {
  for (std::size_t i = 0; i < 4; ++i) {
    bytes[at + i] = static_cast<std::uint8_t>(value >> (8 * i));
  }
}

// Makes the checksum of the picture's header at `at` right again.
void Mend(Bytes& bytes, std::size_t at) { Put32(bytes, at + 48, bn::core::Crc32(std::span(bytes).subspan(at, 48))); }

// The key of a picture with the size `width` by `height`, or in a box of that size.
PictureKey SizedTo(std::uint16_t width, std::uint16_t height) {
  PictureKey key = Key();
  key.width = width;
  key.height = height;
  return key;
}

// Stores the picture `width` by `height`, made from an original of the size
// `original`, and returns its rows.
Bytes KeepOf(PictureCache& cache, PictureSize original, std::uint16_t width, std::uint16_t height, bool listed = true) {
  const PictureKey key = SizedTo(width, height);
  Bytes rows = RowsFor(key, static_cast<std::uint8_t>(width));
  Keep(cache, key, rows, {}, listed, original);
  return rows;
}

// How often `storage` opened the cache's file since the test cleared its calls.
// The fake records no openings, so this counts the reads of the file's header,
// which the cache makes once for each.
std::size_t Openings(const FakeStorage& storage) {
  return static_cast<std::size_t>(std::count_if(storage.reads.begin(), storage.reads.end(),
                                                [](const FakeStorage::ReadCall& call) { return call.offset == 0; }));
}

// Someone takes the card out and puts it back.
void TakeOutAndPutBack(FakeStorage& storage) {
  storage.TakeOut();
  storage.PutBack();
  ASSERT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
}

TEST(PictureCache, ReturnsThePictureItStored) {
  for (const std::uint16_t levels : {std::uint16_t{2}, std::uint16_t{4}, std::uint16_t{16}, std::uint16_t{256}}) {
    FakeStorage storage;
    ASSERT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
    Gathering made(storage);
    PictureKey key = Key();
    key.levels = levels;
    const Bytes rows = RowsFor(key);
    Keep(made.cache, key, rows);
    Gathering again(storage);  // As after a restart.
    made.cache.Close();
    for (PictureCache* cache : {&made.cache, &again.cache}) {
      for (const std::size_t atATime : {std::size_t{1}, std::size_t{2}, std::size_t{5}}) {
        Bytes read;
        EXPECT_EQ(ReadBack(*cache, key, read, atATime), PictureCacheStatus::kOk) << levels;
        EXPECT_EQ(read, rows) << levels;
      }
    }
    made.cache.Close();
    again.cache.Close();
    EXPECT_EQ(storage.OpenCount(), 0);
  }
}

TEST(PictureCache, CreatesItsFileAndTheFoldersAboveItThatAreMissing) {
  FakeStorage storage;
  ASSERT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
  Bytes buffer(2 * kSector);
  PictureCache cache(storage);
  cache.GatherIn(buffer);
  cache.Use("/.reader/cache/pictures", 1, 0);
  EXPECT_EQ(cache.BeginRead(Key()), PictureCacheStatus::kMissing);
  EXPECT_FALSE(storage.entries.contains("/.reader"));  // Looking for a picture creates nothing.
  Keep(cache, Key(), RowsFor(Key()));
  EXPECT_TRUE(storage.entries.contains("/.reader"));
  EXPECT_TRUE(storage.entries.contains("/.reader/cache"));
  EXPECT_TRUE(storage.entries.contains("/.reader/cache/pictures"));
  EXPECT_TRUE(There(cache, Key()));
  // A file at the top of the card has no folder to create.
  cache.Use("/pictures", 1, 0);
  Keep(cache, Key(), RowsFor(Key()));
  EXPECT_TRUE(There(cache, Key()));
}

TEST(PictureCache, PacksEachPixelInAsFewBitsAsItsLevelsNeed) {
  EXPECT_EQ(PictureCache::BitsFor(1), 0U);
  EXPECT_EQ(PictureCache::BitsFor(2), 1U);
  EXPECT_EQ(PictureCache::BitsFor(3), 2U);
  EXPECT_EQ(PictureCache::BitsFor(4), 2U);
  EXPECT_EQ(PictureCache::BitsFor(5), 4U);
  EXPECT_EQ(PictureCache::BitsFor(16), 4U);
  EXPECT_EQ(PictureCache::BitsFor(17), 8U);
  EXPECT_EQ(PictureCache::BitsFor(256), 8U);
  EXPECT_EQ(PictureCache::BitsFor(257), 0U);
  PictureKey key = Key();  // 13 across.
  EXPECT_EQ(PictureCache::RowBytesFor(key), 2U);
  key.levels = 4;
  EXPECT_EQ(PictureCache::RowBytesFor(key), 4U);
  key.levels = 200;
  EXPECT_EQ(PictureCache::RowBytesFor(key), 13U);
}

TEST(PictureCache, HasAListForEachPictureAsFarAsTheMostLists) {
  EXPECT_EQ(PictureCache::ListsFor(0), 128U);
  EXPECT_EQ(PictureCache::ListsFor(128), 128U);
  EXPECT_EQ(PictureCache::ListsFor(129), 256U);
  EXPECT_EQ(PictureCache::ListsFor(4096), 4096U);
  EXPECT_EQ(PictureCache::ListsFor(65535), 4096U);
}

TEST(PictureCache, ReportsAMissingPicture) {
  FakeStorage storage;
  ASSERT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
  Gathering made(storage);
  Bytes read;
  EXPECT_EQ(ReadBack(made.cache, Key(), read), PictureCacheStatus::kMissing);
  EXPECT_EQ(storage.OpenCount(), 0);
  // And in a file that has another picture, of another list.
  Keep(made.cache, Numbered(4), RowsFor(Numbered(4)));
  EXPECT_EQ(ReadBack(made.cache, Key(), read), PictureCacheStatus::kMissing);
}

TEST(PictureCache, ReturnsNoPictureForAKeyThatDiffersInAnyPart) {
  // A change to each part of the key: another file, the same file changed,
  // another size, other levels, turned differently, another list.
  FakeStorage storage;
  ASSERT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
  Gathering made(storage);
  PictureCache& cache = made.cache;
  Keep(cache, Key(), RowsFor(Key()));
  std::vector<PictureKey> others(8, Key());
  others[0].source = PictureKey::PathHash("/drawings/b.svg");
  others[1].sourceSize = 1235;
  others[2].sourceModified = 57;
  others[3].width = 14;
  others[4].height = 6;
  others[5].levels = 4;
  others[6].turn = 3;
  others[7].list = 3 + 128;  // The same list of the 128 that the file has.
  Bytes read;
  for (const PictureKey& other : others) {
    EXPECT_EQ(ReadBack(cache, other, read), PictureCacheStatus::kOther);
    EXPECT_TRUE(read.empty());
  }
  EXPECT_EQ(ReadBack(cache, Key(), read), PictureCacheStatus::kOk);
}

TEST(PictureCache, KeepsEveryPictureOfABook) {
  // Two hundred pictures, more than the file has lists for, some at two sizes.
  FakeStorage storage;
  ASSERT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
  Gathering made(storage);
  std::vector<PictureKey> keys;
  for (std::uint16_t number = 0; number < 200; ++number) {
    for (const std::uint16_t height : {std::uint16_t{5}, std::uint16_t{7}}) {
      if (height == 7 && number % 4 != 0) {
        continue;
      }
      PictureKey key = Numbered(number);
      key.height = height;
      keys.push_back(key);
      Keep(made.cache, key, RowsFor(key, static_cast<std::uint8_t>(number)));
    }
  }
  // Each takes a sector for its header and one for its rows, after the file's
  // header and a sector of lists.
  EXPECT_EQ(File(storage).size(), kFirst + (2 * keys.size() * kSector));
  made.cache.Close();
  Gathering again(storage);
  for (const PictureKey& key : keys) {
    storage.reads.clear();
    Bytes read;
    ASSERT_EQ(ReadBack(again.cache, key, read), PictureCacheStatus::kOk) << key.list;
    EXPECT_EQ(read, RowsFor(key, static_cast<std::uint8_t>(key.list))) << key.list;
    // The list's entry, at most four headers, and the rows. The first search
    // reads the file's header too.
    EXPECT_LE(storage.reads.size(), key == keys.front() ? 7U : 6U) << key.list;
  }
}

TEST(PictureCache, KeepsItsFileOpenBetweenPictures) {
  FakeStorage storage;
  ASSERT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
  Gathering made(storage);
  PictureCache& cache = made.cache;
  for (std::uint16_t list = 0; list < 5; ++list) {
    Keep(cache, Numbered(list), RowsFor(Numbered(list)));
  }
  EXPECT_EQ(storage.OpenCount(), 1);
  EXPECT_EQ(Openings(storage), 0U);  // It has been open since the cache created it.
  // Settle() closes a file that is open for writing, and no other.
  cache.Settle();
  EXPECT_EQ(storage.OpenCount(), 0);
  storage.reads.clear();
  for (std::uint16_t list = 0; list < 5; ++list) {
    EXPECT_TRUE(There(cache, Numbered(list)));
    cache.Settle();
    EXPECT_EQ(storage.OpenCount(), 1);
  }
  EXPECT_EQ(Openings(storage), 1U);
  // The same file named again stays open, and another does not.
  cache.Use(kPath, 10, kOwner);
  EXPECT_EQ(storage.OpenCount(), 1);
  cache.Use("/.pictures/other", 10, kOwner);
  EXPECT_EQ(storage.OpenCount(), 0);
  EXPECT_FALSE(There(cache, Numbered(0)));
}

TEST(PictureCache, StartsTheFileOverForAnotherOwnerOrNumberOfLists) {
  for (const bool owner : {true, false}) {
    FakeStorage storage;
    ASSERT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
    Gathering made(storage);
    PictureCache& cache = made.cache;
    for (std::uint16_t list = 0; list < 9; ++list) {
      Keep(cache, Numbered(list), RowsFor(Numbered(list)));
    }
    const std::size_t before = File(storage).size();
    cache.Use(kPath, owner ? 10 : 129, owner ? kOwner + 1 : kOwner);
    Bytes read;
    EXPECT_EQ(ReadBack(cache, Numbered(0), read), PictureCacheStatus::kOther);
    // Looking changes nothing: the first owner's pictures are still there.
    cache.Use(kPath, 10, kOwner);
    EXPECT_TRUE(There(cache, Numbered(0)));
    cache.Use(kPath, owner ? 10 : 129, owner ? kOwner + 1 : kOwner);
    Keep(cache, Numbered(1), RowsFor(Numbered(1)));
    EXPECT_LT(File(storage).size(), before);
    EXPECT_TRUE(There(cache, Numbered(1)));
    EXPECT_FALSE(There(cache, Numbered(0)));
    cache.Use(kPath, 10, kOwner);
    EXPECT_EQ(ReadBack(cache, Numbered(1), read), PictureCacheStatus::kOther);
  }
}

TEST(PictureCache, StartsAFullFileOver) {
  // Room for the header, the lists and three pictures of two sectors.
  FakeStorage storage;
  ASSERT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
  Gathering made(storage, 2 * kSector, kFirst + (6 * kSector));
  PictureCache& cache = made.cache;
  for (std::uint16_t list = 0; list < 3; ++list) {
    Keep(cache, Numbered(list), RowsFor(Numbered(list)));
  }
  EXPECT_EQ(File(storage).size(), kFirst + (6 * kSector));
  Keep(cache, Numbered(3), RowsFor(Numbered(3)));
  EXPECT_EQ(File(storage).size(), kFirst + (2 * kSector));
  EXPECT_TRUE(There(cache, Numbered(3)));
  EXPECT_FALSE(There(cache, Numbered(0)));
  // One larger than the file can be is not one that the cache can store.
  PictureKey large = Key();
  large.height = 4 * kSector;
  EXPECT_EQ(cache.BeginWrite(large), PictureCacheStatus::kMisused);
}

TEST(PictureCache, SearchesTheNewestPicturesOfAListAndNoFurther) {
  FakeStorage storage;
  ASSERT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
  Gathering made(storage);
  PictureCache& cache = made.cache;
  const auto count = static_cast<std::uint16_t>(PictureCache::kLooks + 1);
  for (std::uint16_t size = 1; size <= count; ++size) {
    Keep(cache, Sized(size), RowsFor(Sized(size)));
  }
  storage.reads.clear();
  Bytes read;
  EXPECT_EQ(ReadBack(cache, Sized(1), read), PictureCacheStatus::kOther);
  EXPECT_EQ(storage.reads.size(), 1 + PictureCache::kLooks);  // The list's entry, and the headers.
  for (std::uint16_t size = 2; size <= count; ++size) {
    EXPECT_TRUE(There(cache, Sized(size))) << size;
  }
  // The newest is found first.
  storage.reads.clear();
  ASSERT_EQ(cache.BeginRead(Sized(count)), PictureCacheStatus::kOk);
  EXPECT_EQ(storage.reads.size(), 2U);
  // Stored again, the oldest is the newest.
  Keep(cache, Sized(1), RowsFor(Sized(1)));
  EXPECT_TRUE(There(cache, Sized(1)));
  EXPECT_FALSE(There(cache, Sized(2)));
}

TEST(PictureSize, FitsInABoxWithItsProportions) {
  struct Case {
    PictureSize picture, box, fitted;
  };
  for (const Case& c :
       {Case{{40, 20}, {100, 100}, {100, 50}}, Case{{20, 40}, {100, 100}, {50, 100}},
        Case{{200, 100}, {100, 100}, {100, 50}}, Case{{100, 400}, {100, 100}, {25, 100}},
        Case{{100, 100}, {100, 100}, {100, 100}},
        // Both sides are rounded down, and neither to nothing.
        Case{{200, 300}, {67, 101}, {67, 100}}, Case{{300, 7}, {20, 20}, {20, 1}},
        Case{{65535, 1}, {480, 800}, {480, 1}}, Case{{1, 65535}, {480, 800}, {1, 800}},
        // Whatever a file on the card states.
        Case{{1, UINT32_MAX}, {65535, 65535}, {1, 65535}}, Case{{UINT32_MAX, UINT32_MAX}, {65535, 3}, {3, 3}}}) {
    EXPECT_EQ(c.picture.FittedTo(c.box), c.fitted)
        << c.picture.width << "x" << c.picture.height << " in " << c.box.width << "x" << c.box.height;
  }
}

TEST(PictureCache, FindsThePictureThatFitsABoxByTheSizeOfItsOriginal) {
  FakeStorage storage;
  ASSERT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
  Gathering made(storage);
  constexpr PictureSize kOriginal{.width = 200, .height = 300};
  const Bytes small = KeepOf(made.cache, kOriginal, 67, 100);
  const Bytes large = KeepOf(made.cache, kOriginal, 110, 165);
  made.cache.Close();
  Gathering again(storage);  // As after a restart.
  struct Case {
    PictureKey box;
    PictureKey picture;
    const Bytes& rows;
  };
  // A box that is too high for the picture, one that is too wide, and one of the
  // picture's own size.
  for (const Case& c :
       {Case{SizedTo(67, 101), SizedTo(67, 100), small}, Case{SizedTo(110, 400), SizedTo(110, 165), large},
        Case{SizedTo(480, 165), SizedTo(110, 165), large}, Case{SizedTo(67, 100), SizedTo(67, 100), small}}) {
    PictureKey key = c.box;
    storage.reads.clear();
    const PictureCacheStatus status = again.cache.BeginReadFitted(key);
    EXPECT_EQ(status, PictureCacheStatus::kOk) << c.box.width << "x" << c.box.height;
    EXPECT_EQ(key, c.picture) << key.width << "x" << key.height;
    // The file's header where it opens the file, the list, and at most two pictures.
    EXPECT_LE(storage.reads.size(), 4U);
    Bytes read;
    EXPECT_EQ(ReadOn(again.cache, key, status, read), PictureCacheStatus::kOk);
    EXPECT_EQ(read, c.rows);
  }
}

TEST(PictureCache, FindsNoPictureForABoxThatItWouldNotFitAsLargeAsCanBe) {
  FakeStorage storage;
  ASSERT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
  Gathering made(storage);
  constexpr PictureSize kOriginal{.width = 200, .height = 300};
  KeepOf(made.cache, kOriginal, 40, 60);
  const auto status = [&made](PictureKey box) {
    const PictureKey before = box;
    const PictureCacheStatus found = made.cache.BeginReadFitted(box);
    EXPECT_TRUE(found == PictureCacheStatus::kOk || (box == before && !made.cache.Where())) << "the key is unchanged";
    return found;
  };
  EXPECT_EQ(status(SizedTo(40, 70)), PictureCacheStatus::kOk);
  EXPECT_EQ(status(SizedTo(41, 70)), PictureCacheStatus::kOther) << "it is larger there";
  EXPECT_EQ(status(SizedTo(40, 59)), PictureCacheStatus::kOther) << "it is smaller there";
  PictureKey another = SizedTo(40, 70);
  another.sourceModified ^= 1U;
  EXPECT_EQ(status(another), PictureCacheStatus::kOther) << "another picture";
  another = SizedTo(40, 70);
  another.levels = 4;
  EXPECT_EQ(status(another), PictureCacheStatus::kOther) << "another panel";
  another = SizedTo(40, 70);
  another.list = 4;
  EXPECT_EQ(status(another), PictureCacheStatus::kMissing) << "another list";
  EXPECT_EQ(status(SizedTo(0, 70)), PictureCacheStatus::kMisused);

  // A picture stored without the size of its original is found by its own size.
  KeepOf(made.cache, {}, 80, 120);
  EXPECT_EQ(status(SizedTo(80, 120)), PictureCacheStatus::kOther);
  EXPECT_EQ(made.cache.BeginRead(SizedTo(80, 120)), PictureCacheStatus::kOk);
  // Stored again with it, the picture takes its own place, and is found by both.
  const std::size_t bytes = File(storage).size();
  KeepOf(made.cache, kOriginal, 80, 120);
  EXPECT_EQ(File(storage).size(), bytes);
  EXPECT_EQ(status(SizedTo(80, 999)), PictureCacheStatus::kOk);
  // An unlisted one is found by neither.
  KeepOf(made.cache, kOriginal, 90, 135, /*listed=*/false);
  EXPECT_EQ(status(SizedTo(90, 200)), PictureCacheStatus::kDamaged);
}

TEST(PictureCache, KeepsTheSizeOfTheOriginalWhenItUnlistsAPicture) {
  FakeStorage storage;
  ASSERT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
  Gathering made(storage);
  KeepOf(made.cache, {.width = 200, .height = 300}, 40, 60);
  const std::uint32_t at = made.cache.Stored().at;
  made.cache.Settle();
  File(storage)[at + kSector + 3] ^= 0x10U;
  PictureKey key = SizedTo(40, 70);
  Bytes read;
  // Another write in between, of a picture with another original.
  made.cache.End();
  Keep(made.cache, Numbered(9), RowsFor(Numbered(9)), {}, true, {.width = 7, .height = 8});
  const PictureCacheStatus found = made.cache.BeginReadFitted(key);
  EXPECT_EQ(ReadOn(made.cache, key, found, read), PictureCacheStatus::kDamaged);
  EXPECT_EQ(File(storage)[at + 13], 1U) << "it is unlisted";
  EXPECT_EQ(Get32(File(storage), at + 40), 200U);
  EXPECT_EQ(Get32(File(storage), at + 44), 300U);
  key = SizedTo(40, 70);
  EXPECT_EQ(made.cache.BeginReadFitted(key), PictureCacheStatus::kDamaged);
}

TEST(PictureCache, StoresAPictureAgainInItsOwnPlace) {
  FakeStorage storage;
  ASSERT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
  Gathering made(storage);
  PictureCache& cache = made.cache;
  for (const std::uint16_t size : {std::uint16_t{4}, std::uint16_t{5}, std::uint16_t{6}}) {
    Keep(cache, Sized(size), RowsFor(Sized(size)));
  }
  const std::size_t before = File(storage).size();
  for (std::uint8_t time = 1; time < 4; ++time) {
    Keep(cache, Sized(5), RowsFor(Sized(5), time));
    Bytes read;
    EXPECT_EQ(ReadBack(cache, Sized(5), read), PictureCacheStatus::kOk);
    EXPECT_EQ(read, RowsFor(Sized(5), time));
  }
  EXPECT_EQ(File(storage).size(), before);
  EXPECT_TRUE(There(cache, Sized(4)));
  EXPECT_TRUE(There(cache, Sized(6)));
}

TEST(PictureCache, FindsNoUnfinishedPictureAndWritesTheNextOverIt) {
  // Abandoned after some rows, as after a button press: with two sectors of
  // memory, once the cache has written some of them.
  FakeStorage storage;
  ASSERT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
  Gathering made(storage);
  PictureCache& cache = made.cache;
  Keep(cache, Sized(4), RowsFor(Sized(4)));
  const std::size_t before = File(storage).size();
  PictureKey large = Sized(900);
  const Bytes rows = RowsFor(large);
  for (const bool closed : {false, true}) {
    ASSERT_EQ(cache.BeginWrite(large), PictureCacheStatus::kOk);
    ASSERT_EQ(cache.WriteRows(std::span(rows).first(1600)), PictureCacheStatus::kOk);
    EXPECT_GT(File(storage).size(), before);
    if (closed) {
      cache.Close();
    } else {
      cache.End();
    }
    Bytes read;
    EXPECT_EQ(ReadBack(cache, large, read), PictureCacheStatus::kOther);
    EXPECT_TRUE(There(cache, Sized(4)));
  }
  Keep(cache, Sized(6), RowsFor(Sized(6)));
  EXPECT_EQ(cache.Stored().at, before);
  EXPECT_TRUE(There(cache, Sized(6)));
  EXPECT_TRUE(There(cache, Sized(4)));
  // A cache that has only just started cannot tell what the last one abandoned,
  // so it begins at the end of the file.
  cache.Close();
  const std::size_t end = File(storage).size();
  Gathering again(storage);
  Keep(again.cache, Sized(7), RowsFor(Sized(7)));
  EXPECT_EQ(again.cache.Stored().at, end);
  EXPECT_TRUE(There(again.cache, Sized(4)));
  EXPECT_TRUE(There(again.cache, Sized(6)));
}

TEST(PictureCache, KeepsTheOldCopyUntilItWritesOverIt) {
  // A picture begun again and abandoned before its first write leaves the copy
  // that was there. Once a write has gone over that copy, no search finds it.
  FakeStorage storage;
  ASSERT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
  Gathering made(storage);
  PictureCache& cache = made.cache;
  const PictureKey key = Sized(900);
  const Bytes rows = RowsFor(key);
  Keep(cache, Sized(4), RowsFor(Sized(4)));
  Keep(cache, key, rows);
  ASSERT_EQ(cache.BeginWrite(key), PictureCacheStatus::kOk);
  ASSERT_EQ(cache.WriteRows(std::span(rows).first(2)), PictureCacheStatus::kOk);
  Bytes read;
  EXPECT_EQ(ReadBack(cache, key, read), PictureCacheStatus::kOk);
  EXPECT_EQ(read, rows);
  ASSERT_EQ(cache.BeginWrite(key), PictureCacheStatus::kOk);
  ASSERT_EQ(cache.WriteRows(std::span(rows).first(1600)), PictureCacheStatus::kOk);
  EXPECT_EQ(cache.BeginRead(key), PictureCacheStatus::kDamaged) << "the search itself does not find it";
  EXPECT_TRUE(There(cache, Sized(4)));  // The one before it in the list.
  Keep(cache, key, rows);
  EXPECT_TRUE(There(cache, key));
}

TEST(PictureCache, LosesAtMostTheListOfAPictureToALossOfPower) {
  // The power fails at each change that storing a picture makes, for a new
  // picture and for one that is there already, of more rows than the memory
  // holds, and the card keeps all, none or some of what was not synced. The
  // pictures of other lists are there afterwards. So are the others of the same
  // list, unless the card kept the list's entry and not the picture that it
  // leads to.
  const PictureKey key = Sized(900);
  for (const auto unsynced : {FakeStorage::Unsynced::kLost, FakeStorage::Unsynced::kKept,
                              FakeStorage::Unsynced::kInPlace, FakeStorage::Unsynced::kLastOnly}) {
    const bool inOrder = unsynced == FakeStorage::Unsynced::kLost || unsynced == FakeStorage::Unsynced::kKept;
    for (const bool there : {false, true}) {
      bool finished = false;
      for (int changes = 0; !finished; ++changes) {
        SCOPED_TRACE(testing::Message() << static_cast<int>(unsynced) << ", " << there << ", after " << changes);
        ASSERT_LT(changes, 20);
        FakeStorage storage;
        storage.unsynced = unsynced;
        ASSERT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
        {
          Gathering made(storage);
          Keep(made.cache, Numbered(9), RowsFor(Numbered(9)));
          Keep(made.cache, Sized(4), RowsFor(Sized(4)));
          if (there) {
            Keep(made.cache, key, RowsFor(key, 1));
          }
          Keep(made.cache, Sized(6), RowsFor(Sized(6)));
          storage.changesUntilPowerOff = changes;
          finished = made.cache.BeginWrite(key) == PictureCacheStatus::kOk &&
                     made.cache.WriteRows(RowsFor(key, 2)) == PictureCacheStatus::kOk &&
                     made.cache.FinishWrite() == PictureCacheStatus::kOk;
        }
        storage.PowerOn();
        Gathering again(storage);
        EXPECT_TRUE(There(again.cache, Numbered(9)));
        EXPECT_TRUE(There(again.cache, Sized(4)) || !inOrder);
        EXPECT_TRUE(There(again.cache, Sized(6)) || !inOrder);
        Bytes read;
        const PictureCacheStatus status = ReadBack(again.cache, key, read, 900);
        if (status == PictureCacheStatus::kOk) {
          EXPECT_TRUE(read == RowsFor(key, 2) || (there && read == RowsFor(key, 1)));
        }
        EXPECT_TRUE(!finished || status == PictureCacheStatus::kOk);
        // And the cache stores pictures as before.
        for (const std::uint16_t size : {std::uint16_t{900}, std::uint16_t{4}, std::uint16_t{7}}) {
          Keep(again.cache, Sized(size), RowsFor(Sized(size), 3));
        }
        for (const std::uint16_t size : {std::uint16_t{900}, std::uint16_t{4}, std::uint16_t{7}}) {
          EXPECT_EQ(ReadBack(again.cache, Sized(size), read), PictureCacheStatus::kOk) << size;
          EXPECT_EQ(read, RowsFor(Sized(size), 3)) << size;
        }
        EXPECT_TRUE(There(again.cache, Numbered(9)));
      }
    }
  }
}

TEST(PictureCache, ReturnsOnlyWholePicturesAfterAWriteThatTheLossOfPowerCutShort) {
  // The sector that the card was writing holds garbage. Where that is a sector
  // of lists, every picture of those lists is made again.
  const PictureKey key = Sized(900);
  bool finished = false;
  for (int changes = 0; !finished; ++changes) {
    SCOPED_TRACE(changes);
    ASSERT_LT(changes, 20);
    FakeStorage storage;
    storage.unsynced = FakeStorage::Unsynced::kKept;
    storage.tornBytes = 700;
    storage.tornSpoilsSectors = true;
    ASSERT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
    {
      Gathering made(storage);
      Keep(made.cache, Sized(4), RowsFor(Sized(4)));
      storage.changesUntilPowerOff = changes;
      finished = made.cache.BeginWrite(key) == PictureCacheStatus::kOk &&
                 made.cache.WriteRows(RowsFor(key, 2)) == PictureCacheStatus::kOk &&
                 made.cache.FinishWrite() == PictureCacheStatus::kOk;
    }
    storage.PowerOn();
    Gathering again(storage);
    for (const PictureKey& one : {Sized(4), key}) {
      Bytes read;
      if (ReadBack(again.cache, one, read) == PictureCacheStatus::kOk) {
        EXPECT_EQ(read, RowsFor(one, one == key ? 2 : 0));
      }
      Keep(again.cache, one, RowsFor(one, 5));
    }
    for (const PictureKey& one : {Sized(4), key}) {
      Bytes read;
      EXPECT_EQ(ReadBack(again.cache, one, read), PictureCacheStatus::kOk);
      EXPECT_EQ(read, RowsFor(one, 5));
    }
  }
}

TEST(PictureCache, FindsNoCopyThatALossOfPowerLeftHalfWrittenOver) {
  // The picture fits in the memory with its header, and the write over its copy
  // stops after the header's sector: the rows are still the copy's. No search
  // finds it then, rather than find it and come to the damage at its last row.
  bool finished = false;
  for (int changes = 0; !finished; ++changes) {
    SCOPED_TRACE(changes);
    ASSERT_LT(changes, 10);
    FakeStorage storage;
    storage.unsynced = FakeStorage::Unsynced::kKept;
    storage.tornBytes = kSector;
    ASSERT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
    {
      Gathering made(storage);
      Keep(made.cache, Key(), RowsFor(Key(), 1));
      storage.changesUntilPowerOff = changes;
      finished = made.cache.BeginWrite(Key()) == PictureCacheStatus::kOk &&
                 made.cache.WriteRows(RowsFor(Key(), 2)) == PictureCacheStatus::kOk &&
                 made.cache.FinishWrite() == PictureCacheStatus::kOk;
    }
    storage.PowerOn();
    Gathering again(storage);
    if (again.cache.BeginRead(Key()) == PictureCacheStatus::kOk) {
      EXPECT_TRUE(There(again.cache, Key()));
    }
  }
}

TEST(PictureCache, ReportsAFileThatDiffersFromWhatItWroteAsDamaged) {
  const Bytes rows = RowsFor(Key());
  struct Harm {
    const char* what;
    std::size_t at;  // A byte changed, or
    bool cut;        // the file cut short there.
  };
  for (const Harm harm : {Harm{.what = "the file's magic", .at = 0, .cut = false},
                          Harm{.what = "the file's version", .at = 4, .cut = false},
                          Harm{.what = "how many lists", .at = 9, .cut = false},
                          Harm{.what = "the owner", .at = 17, .cut = false},
                          Harm{.what = "the file's checksum", .at = 25, .cut = false},
                          Harm{.what = "the list's entry, past the end", .at = kSector + 12 + 2, .cut = false},
                          Harm{.what = "the list's entry, inside a sector", .at = kSector + 12, .cut = false},
                          Harm{.what = "a picture's magic", .at = kFirst, .cut = false},
                          Harm{.what = "a picture's version", .at = kFirst + 4, .cut = false},
                          Harm{.what = "the rows' checksum", .at = kFirst + 33, .cut = false},
                          Harm{.what = "the picture before", .at = kFirst + 37, .cut = false},
                          Harm{.what = "the header's checksum", .at = kFirst + 41, .cut = false},
                          Harm{.what = "the first row", .at = kFirst + kSector, .cut = false},
                          Harm{.what = "the last row", .at = kFirst + kSector + rows.size() - 1, .cut = false},
                          Harm{.what = "empty", .at = 0, .cut = true},
                          Harm{.what = "cut in the file's header", .at = 30, .cut = true},
                          Harm{.what = "cut in the lists", .at = kSector + 100, .cut = true},
                          Harm{.what = "cut at the lists' end", .at = kFirst, .cut = true},
                          Harm{.what = "cut in the picture's header", .at = kFirst + 100, .cut = true},
                          Harm{.what = "cut at the header's end", .at = kFirst + kSector, .cut = true},
                          Harm{.what = "cut in the rows' sector", .at = kFirst + (2 * kSector) - 1, .cut = true}}) {
    FakeStorage storage;
    ASSERT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
    Gathering made(storage);
    PictureCache& cache = made.cache;
    Keep(cache, Key(), rows);
    cache.Close();
    if (harm.cut) {
      File(storage).resize(harm.at);
    } else {
      File(storage)[harm.at] ^= 0x10U;
    }
    Bytes read;
    EXPECT_EQ(ReadBack(cache, Key(), read), PictureCacheStatus::kDamaged) << harm.what;
    // And stores the picture again, where a search finds it.
    Keep(cache, Key(), rows);
    EXPECT_EQ(ReadBack(cache, Key(), read), PictureCacheStatus::kOk) << harm.what;
    EXPECT_EQ(read, rows) << harm.what;
    EXPECT_EQ(File(storage).size() % kSector, 0U) << harm.what;
  }
}

TEST(PictureCache, FollowsNoListThatLeadsForward) {
  // A picture whose header says, with a right checksum, that the one before it
  // in its list is itself, or comes after it.
  for (const std::uint32_t before : {kFirst, kFirst + std::uint32_t{2 * kSector}, 0xFFFFFE00U}) {
    FakeStorage storage;
    ASSERT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
    Gathering made(storage);
    PictureCache& cache = made.cache;
    Keep(cache, Sized(4), RowsFor(Sized(4)));
    Keep(cache, Sized(6), RowsFor(Sized(6)));
    cache.Close();
    Put32(File(storage), kFirst + 36, before);
    Mend(File(storage), kFirst);
    storage.reads.clear();
    Bytes read;
    EXPECT_EQ(ReadBack(cache, Sized(5), read), PictureCacheStatus::kDamaged) << before;
    EXPECT_EQ(storage.reads.size(), 4U) << before;  // The file's header, the entry, and each picture's header.
    EXPECT_TRUE(There(cache, Sized(4))) << before;
    EXPECT_TRUE(There(cache, Sized(6))) << before;
  }
}

TEST(PictureCache, FollowsNoListWhosePicturesOverlap) {
  // A picture whose header says, with right checksums, that its rows run into
  // the next picture of its list. Stored again in that place, it would write
  // over the next picture's header.
  FakeStorage storage;
  ASSERT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
  Gathering made(storage);
  PictureCache& cache = made.cache;
  Keep(cache, Sized(4), RowsFor(Sized(4)));
  Keep(cache, Sized(6), RowsFor(Sized(6)));
  cache.Close();
  const PictureKey overlapping = Sized(300);  // Two sectors of rows, where there is one before the next picture.
  const std::size_t rowBytes = PictureCache::RowBytesFor(overlapping) * overlapping.height;
  Bytes& file = File(storage);
  file[kFirst + 10] = static_cast<std::uint8_t>(overlapping.height & 0xFFU);
  file[kFirst + 11] = static_cast<std::uint8_t>(overlapping.height >> 8U);
  Put32(file, kFirst + 32, bn::core::Crc32(std::span(file).subspan(kFirst + kSector, rowBytes)));
  Mend(file, kFirst);
  const std::size_t end = file.size();
  storage.reads.clear();
  EXPECT_EQ(cache.BeginRead(overlapping), PictureCacheStatus::kDamaged);
  EXPECT_EQ(storage.reads.size(), 4U);  // The file's header, the entry, and each picture's header.
  // Stored again, it goes after all the others, and both can be read.
  Keep(cache, overlapping, RowsFor(overlapping));
  EXPECT_EQ(cache.Stored().at, end);
  EXPECT_TRUE(There(cache, overlapping));
  EXPECT_TRUE(There(cache, Sized(6)));
}

TEST(PictureCache, ReportsAFileThatShrinksDuringAReadAsDamagedAtOnce) {
  // Storage that returns fewer bytes than the file was found to hold: the cache
  // reports it at that read, and returns none of the memory's earlier contents
  // as rows.
  FakeStorage storage;
  ASSERT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
  Gathering made(storage);
  PictureCache& cache = made.cache;
  Keep(cache, Key(), RowsFor(Key()));
  ASSERT_EQ(cache.BeginRead(Key()), PictureCacheStatus::kOk);
  File(storage).resize(File(storage).size() - 3);
  Bytes row(PictureCache::RowBytesFor(Key()), 0xEE);
  EXPECT_EQ(cache.ReadRows(row), PictureCacheStatus::kDamaged);
  EXPECT_EQ(storage.OpenCount(), 0);
}

TEST(PictureCache, RejectsInvalidCalls) {
  FakeStorage storage;
  ASSERT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
  Gathering made(storage);
  PictureCache& cache = made.cache;
  PictureKey none = Key();
  none.width = 0;
  EXPECT_EQ(cache.BeginWrite(none), PictureCacheStatus::kMisused);
  PictureKey levels = Key();
  levels.levels = 1;
  EXPECT_EQ(cache.BeginRead(levels), PictureCacheStatus::kMisused);
  levels.levels = 257;
  EXPECT_EQ(cache.BeginWrite(levels), PictureCacheStatus::kMisused);
  // A picture of 3.6 GB, more than the longest file.
  PictureKey large = Key();
  large.width = 60000;
  large.height = 60000;
  large.levels = 256;
  EXPECT_EQ(cache.BeginRead(large), PictureCacheStatus::kMisused);
  EXPECT_EQ(cache.BeginWrite(large), PictureCacheStatus::kMisused);
  // Rows before anything has begun, rows that are not whole, more rows than the
  // picture has, and a write finished too soon.
  const Bytes rows = RowsFor(Key());
  Bytes into(2);
  EXPECT_EQ(cache.WriteRows(std::span(rows).first(2)), PictureCacheStatus::kMisused);
  EXPECT_EQ(cache.ReadRows(into), PictureCacheStatus::kMisused);
  ASSERT_EQ(cache.BeginWrite(Key()), PictureCacheStatus::kOk);
  EXPECT_EQ(cache.WriteRows(std::span(rows).first(3)), PictureCacheStatus::kMisused);
  EXPECT_EQ(cache.FinishWrite(), PictureCacheStatus::kMisused);
  Bytes more = rows;
  more.resize(rows.size() + PictureCache::RowBytesFor(Key()));
  EXPECT_EQ(cache.WriteRows(more), PictureCacheStatus::kMisused);
  ASSERT_EQ(cache.WriteRows(rows), PictureCacheStatus::kOk);
  ASSERT_EQ(cache.FinishWrite(), PictureCacheStatus::kOk);
  ASSERT_EQ(cache.BeginRead(Key()), PictureCacheStatus::kOk);
  Bytes tooMany(more.size());
  EXPECT_EQ(cache.ReadRows(tooMany), PictureCacheStatus::kMisused);
  cache.Close();
}

TEST(PictureCache, RejectsEveryCallUntilItHasAFileAndASectorToGatherIn) {
  FakeStorage storage;
  ASSERT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
  PictureCache cache(storage);
  const auto rejects = [&cache] {
    return cache.BeginWrite(Key()) == PictureCacheStatus::kMisused &&
           cache.BeginRead(Key()) == PictureCacheStatus::kMisused &&
           cache.Resume(Key(), {.at = kFirst}, 0) == PictureCacheStatus::kMisused;
  };
  Bytes enough(kSector);
  cache.GatherIn(enough);
  EXPECT_TRUE(rejects());
  cache.Use("/" + std::string(PictureCache::kLongestPath, 'a'), 1, 0);
  EXPECT_TRUE(rejects());
  cache.Use(kPath, 1, 0);
  Bytes small(kSector - 1);
  cache.GatherIn(small);
  EXPECT_TRUE(rejects());
  EXPECT_FALSE(storage.entries.contains("/.pictures"));
  cache.GatherIn(enough);
  Keep(cache, Key(), RowsFor(Key()));
  Bytes read;
  EXPECT_EQ(ReadBack(cache, Key(), read), PictureCacheStatus::kOk);
  EXPECT_EQ(read, RowsFor(Key()));
  // Given other memory partway through a read, the cache ends what it had
  // begun.
  ASSERT_EQ(cache.BeginRead(Key()), PictureCacheStatus::kOk);
  cache.GatherIn(small);
  EXPECT_EQ(storage.OpenCount(), 0);
  Bytes into(PictureCache::RowBytesFor(Key()));
  EXPECT_EQ(cache.ReadRows(into), PictureCacheStatus::kMisused);
}

TEST(PictureCache, ReportsWhenStorageFails) {
  FakeStorage storage;
  ASSERT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
  Gathering made(storage);
  PictureCache& cache = made.cache;
  storage.failWrites = bn::core::StorageStatus::kNoSpace;
  EXPECT_EQ(cache.BeginWrite(Key()), PictureCacheStatus::kStoreFailed);
  EXPECT_EQ(storage.OpenCount(), 0);
  storage.failWrites = bn::core::StorageStatus::kOk;
  Keep(cache, Key(), RowsFor(Key()));
  storage.failReads = true;
  Bytes read;
  EXPECT_EQ(ReadBack(cache, Key(), read), PictureCacheStatus::kStoreFailed);
  EXPECT_EQ(cache.BeginWrite(Key()), PictureCacheStatus::kStoreFailed);
  EXPECT_EQ(storage.OpenCount(), 0);
  // What it had stored is still there.
  storage.failReads = false;
  EXPECT_EQ(ReadBack(cache, Key(), read), PictureCacheStatus::kOk);
  // A sync that fails: what was written may not be on the card.
  storage.failSyncs = true;
  ASSERT_EQ(cache.BeginWrite(Sized(6)), PictureCacheStatus::kOk);
  ASSERT_EQ(cache.WriteRows(RowsFor(Sized(6))), PictureCacheStatus::kOk);
  EXPECT_EQ(cache.FinishWrite(), PictureCacheStatus::kStoreFailed);
  EXPECT_EQ(storage.OpenCount(), 0);
}

TEST(PictureCache, OpensAgainAFileThatStorageHasFinished) {
  // The card taken out and put back: storage fails every call on a file that
  // was open. The next call opens the file again.
  FakeStorage storage;
  ASSERT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
  Gathering made(storage);
  PictureCache& cache = made.cache;
  const PictureKey key = Sized(900);
  const Bytes rows = RowsFor(key);
  Keep(cache, key, rows);
  cache.Settle();
  Bytes read;
  ASSERT_EQ(ReadBack(cache, key, read), PictureCacheStatus::kOk);
  ASSERT_NO_FATAL_FAILURE(TakeOutAndPutBack(storage));
  EXPECT_EQ(ReadBack(cache, key, read), PictureCacheStatus::kOk);
  ASSERT_EQ(cache.BeginRead(key), PictureCacheStatus::kOk);
  Bytes piece(2 * PictureCache::RowBytesFor(key));
  ASSERT_EQ(cache.ReadRows(piece), PictureCacheStatus::kOk);
  const std::optional<PictureCache::Mark> mark = cache.Where();
  if (!mark) {
    FAIL() << "a read under way said nothing of where it stood";
  }
  ASSERT_NO_FATAL_FAILURE(TakeOutAndPutBack(storage));
  EXPECT_EQ(ReadFrom(cache, key, *mark, read), PictureCacheStatus::kOk);
  EXPECT_TRUE(std::equal(read.begin(), read.end(), rows.begin() + static_cast<std::ptrdiff_t>(piece.size())));
  ASSERT_NO_FATAL_FAILURE(TakeOutAndPutBack(storage));
  Keep(cache, Sized(4), RowsFor(Sized(4)));
  EXPECT_TRUE(There(cache, Sized(4)));
  EXPECT_TRUE(There(cache, key));
}

TEST(PictureCache, FillsTheRestOfEachSectorWithZeros) {
  // The cache writes the headers and the end of the rows from the memory that
  // it gathered the rows in, and the parts of those sectors that it does not
  // use are zeros: a file has the same bytes whatever that memory held before.
  PictureKey key = Key();
  key.width = 480;
  key.height = 40;
  key.levels = 4;
  std::vector<Bytes> files;
  for (const std::size_t memory : {kSector, std::size_t{4096}, std::size_t{8192}}) {
    FakeStorage storage;
    ASSERT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
    Gathering made(storage, memory);
    std::fill(made.buffer.begin(), made.buffer.end(), std::uint8_t{0xEE});
    Keep(made.cache, key, RowsFor(key, 1));
    files.push_back(File(storage));
  }
  EXPECT_TRUE(files[0] == files[1]);
  EXPECT_TRUE(files[0] == files[2]);
  const Bytes& file = files[0];
  const std::size_t rowsEnd = kFirst + kSector + (std::size_t{120} * 40);
  ASSERT_EQ(file.size(), kFirst + (11 * kSector));
  const auto zeros = [&file](std::size_t from, std::size_t to) {
    return std::all_of(file.begin() + static_cast<std::ptrdiff_t>(from), file.begin() + static_cast<std::ptrdiff_t>(to),
                       [](std::uint8_t byte) { return byte == 0; });
  };
  EXPECT_TRUE(zeros(28, kSector + 12));
  EXPECT_EQ(Get32(file, kSector + 12), kFirst);  // The entry of list 3.
  EXPECT_TRUE(zeros(kSector + 16, kFirst));
  EXPECT_TRUE(zeros(kFirst + 52, kFirst + kSector));
  EXPECT_TRUE(zeros(rowsEnd, file.size()));
  EXPECT_FALSE(zeros(rowsEnd - 1, rowsEnd));
}

TEST(PictureCache, ReadsAndWritesWholeSectorsStartingAtSectorBoundaries) {
  // A write that begins or ends partway through a sector costs a card a read of
  // that sector and a write of all of it. So whatever pieces the rows arrive
  // in, the cache writes them to storage as many whole sectors at a time as it
  // has memory for, beginning each write where a sector begins. The test passes
  // a page of the panel in four levels a band at a time, a row at a time and
  // all at once, to caches with a sector of memory, with eight, with a size
  // that is not a whole number of sectors, and with more than the picture. It
  // also passes a picture whose rows are 13 bytes, which, passed a row at a
  // time, end at every position in a sector, including one byte short of the
  // sector's end and one byte short of the memory's end.
  struct Page {
    std::uint16_t width;
    std::uint16_t height;
    std::uint16_t levels;
    std::size_t rowBytes;
  };
  for (const Page page : {Page{.width = 480, .height = 800, .levels = 4, .rowBytes = 120},
                          Page{.width = 100, .height = 700, .levels = 2, .rowBytes = 13}}) {
    PictureKey key = Key();
    key.width = page.width;
    key.height = page.height;
    key.levels = page.levels;
    const std::size_t rowBytes = PictureCache::RowBytesFor(key);
    ASSERT_EQ(rowBytes, page.rowBytes);
    const Bytes rows = RowsFor(key);
    const std::size_t rowSectors = ((rows.size() + kSector - 1) / kSector) * kSector;
    for (const std::size_t memory : {kSector, std::size_t{4096}, std::size_t{4500}, std::size_t{200000}}) {
      const std::size_t used = memory - (memory % kSector);
      for (const std::size_t rowsAtATime : {std::size_t{26}, std::size_t{1}, std::size_t{800}}) {
        FakeStorage storage;
        ASSERT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
        Gathering made(storage, memory);
        PictureCache& cache = made.cache;
        Keep(cache, Numbered(9), RowsFor(Numbered(9)));
        const std::size_t from = File(storage).size();
        ASSERT_EQ(cache.BeginWrite(key), PictureCacheStatus::kOk);
        storage.written.clear();
        for (std::size_t at = 0; at < rows.size(); at += rowsAtATime * rowBytes) {
          const std::size_t count = std::min(rowsAtATime * rowBytes, rows.size() - at);
          ASSERT_EQ(cache.WriteRows(std::span(rows).subspan(at, count)), PictureCacheStatus::kOk);
        }
        ASSERT_EQ(cache.FinishWrite(), PictureCacheStatus::kOk);

        // The header and the rows; the header again, unless they were all in
        // one write; and the list's sector.
        const std::size_t whole = kSector + rowSectors;
        const std::size_t runs = (whole + used - 1) / used;
        const std::size_t headers = runs == 1 ? 0 : 1;
        ASSERT_EQ(storage.written.size(), runs + headers + 1)
            << memory << " of memory, " << rowsAtATime << " rows at a time";
        for (std::size_t run = 0; run < runs; ++run) {
          EXPECT_EQ(storage.written[run].offset, from + (run * used)) << "write " << run;
          EXPECT_EQ(storage.written[run].size, std::min(used, whole - (run * used))) << "write " << run;
        }
        if (headers == 1) {
          EXPECT_EQ(storage.written[runs].offset, from);
          EXPECT_EQ(storage.written[runs].size, kSector);
        }
        EXPECT_EQ(storage.written.back().offset, kSector);
        EXPECT_EQ(storage.written.back().size, kSector);

        // And read back the same way: the list's entry, the header, the rows.
        storage.reads.clear();
        Bytes read;
        ASSERT_EQ(ReadBack(cache, key, read, rowsAtATime), PictureCacheStatus::kOk);
        EXPECT_TRUE(read == rows);
        const std::size_t rowReads = (rowSectors + used - 1) / used;
        ASSERT_EQ(storage.reads.size(), rowReads + 2) << memory << " of memory, " << rowsAtATime << " rows at a time";
        EXPECT_EQ(storage.reads[0].offset, kSector);
        EXPECT_EQ(storage.reads[1].offset, from);
        for (std::size_t call = 0; call < rowReads; ++call) {
          EXPECT_EQ(storage.reads[call + 2].offset, from + kSector + (call * used)) << "read " << call;
          EXPECT_EQ(storage.reads[call + 2].size, std::min(used, rowSectors - (call * used))) << "read " << call;
        }
      }
    }
  }
}

TEST(PictureCache, ResumesAReadWhereItStoodAfterReadingAnotherPicture) {
  // Two pictures whose rows are 13 bytes, so that a read stops partway
  // through a sector, read a few rows at a time each in turn, as the glyph
  // panel reads two pictures that stand side by side.
  PictureKey one = Key();
  one.width = 100;
  one.height = 90;
  PictureKey two = one;
  two.source = PictureKey::PathHash("/drawings/b.svg");
  const std::size_t rowBytes = PictureCache::RowBytesFor(one);
  ASSERT_EQ(rowBytes, 13U);
  const Bytes oneRows = RowsFor(one, 1);
  const Bytes twoRows = RowsFor(two, 2);
  FakeStorage storage;
  ASSERT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
  Gathering made(storage);
  PictureCache& cache = made.cache;
  Keep(cache, one, oneRows);
  std::uint32_t at[2] = {cache.Stored().at, 0};
  Keep(cache, two, twoRows);
  at[1] = cache.Stored().at;
  EXPECT_FALSE(cache.Where().has_value());
  cache.Settle();

  constexpr std::size_t kBand = 16;
  std::optional<PictureCache::Mark> marks[2];
  Bytes back[2];
  const PictureKey keys[2] = {one, two};
  for (std::size_t band = 0; band * kBand < one.height; ++band) {
    for (std::size_t which = 0; which < 2; ++which) {
      if (const std::optional<PictureCache::Mark> mark = marks[which]) {
        storage.reads.clear();
        ASSERT_EQ(cache.Resume(keys[which], *mark, kBand), PictureCacheStatus::kOk) << band;
        EXPECT_TRUE(storage.reads.empty()) << band;
        EXPECT_EQ(cache.Rows(), mark->rows);
      } else {
        ASSERT_EQ(cache.BeginRead(keys[which]), PictureCacheStatus::kOk) << band;
        storage.reads.clear();
      }
      const std::size_t rows = std::min<std::size_t>(kBand, one.height - cache.Rows());
      for (std::size_t row = 0; row < rows; ++row) {
        Bytes piece(rowBytes);
        ASSERT_EQ(cache.ReadRows(piece), PictureCacheStatus::kOk) << band;
        back[which].insert(back[which].end(), piece.begin(), piece.end());
      }
      // Each visit reads the rows from the start of the sector that holds the
      // first of them. A resumed visit reads only the whole sectors that hold
      // its rows, in one read.
      ASSERT_FALSE(storage.reads.empty());
      for (const FakeStorage::ReadCall& call : storage.reads) {
        EXPECT_EQ(call.offset % kSector, 0U) << band;
        EXPECT_LE(call.size, made.buffer.size()) << band;
      }
      const std::size_t first = at[which] + kSector + (band * kBand * rowBytes);
      const std::size_t start = first - (first % kSector);
      EXPECT_EQ(storage.reads.front().offset, start) << band;
      if (band > 0) {
        const std::size_t stop = first + (rows * rowBytes);
        EXPECT_EQ(storage.reads.size(), 1U) << band;
        EXPECT_EQ(storage.reads.front().size, ((stop - start + kSector - 1) / kSector) * kSector) << band;
      }
      marks[which] = cache.Where();
      EXPECT_EQ(marks[which].has_value(), cache.Rows() < one.height) << band;
    }
  }
  EXPECT_TRUE(back[0] == oneRows);
  EXPECT_TRUE(back[1] == twoRows);
}

TEST(PictureCache, ReadsAsMuchAsItsMemoryHoldsOnceTheRowsAResumedReadExpectedAreRead) {
  // A resumed read that goes on past the rows its caller expected, as the read
  // of a tall picture does once the shorter picture beside it has ended, reads
  // as much as the memory holds again.
  PictureKey key = Key();
  key.width = 100;
  key.height = 700;
  const std::size_t rowBytes = PictureCache::RowBytesFor(key);
  const Bytes rows = RowsFor(key, 5);
  FakeStorage storage;
  ASSERT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
  Gathering made(storage);
  PictureCache& cache = made.cache;
  Keep(cache, key, rows);
  ASSERT_EQ(cache.BeginRead(key), PictureCacheStatus::kOk);
  Bytes back(5 * rowBytes);
  ASSERT_EQ(cache.ReadRows(back), PictureCacheStatus::kOk);
  const std::optional<PictureCache::Mark> mark = cache.Where();
  if (!mark) {
    FAIL() << "a read under way said nothing of where it stood";
  }
  storage.reads.clear();
  ASSERT_EQ(cache.Resume(key, *mark, 2), PictureCacheStatus::kOk);
  Bytes rest((key.height - 5) * rowBytes);
  ASSERT_EQ(cache.ReadRows(rest), PictureCacheStatus::kOk);
  back.insert(back.end(), rest.begin(), rest.end());
  EXPECT_TRUE(back == rows);
  // The sector that holds the next two rows; then as much as the memory holds,
  // and the rest.
  ASSERT_GE(storage.reads.size(), 3U);
  EXPECT_EQ(storage.reads[0].offset, kFirst + kSector);
  EXPECT_EQ(storage.reads[0].size, kSector);
  for (std::size_t call = 1; call < storage.reads.size(); ++call) {
    const FakeStorage::ReadCall& read = storage.reads[call];
    EXPECT_EQ(read.size, std::min(made.buffer.size(), File(storage).size() - read.offset)) << "read " << call;
  }
}

TEST(PictureCache, ResumesNoReadWhoseFileNowHoldsSomethingElse) {
  PictureKey key = Key();
  key.height = 40;
  const Bytes rows = RowsFor(key, 3);
  const std::size_t rowBytes = PictureCache::RowBytesFor(key);
  // Begins a read, reads some rows, and returns where it stands.
  const auto markAfter = [&](PictureCache& cache, std::size_t count) {
    EXPECT_EQ(cache.BeginRead(key), PictureCacheStatus::kOk);
    Bytes piece(count * rowBytes);
    EXPECT_EQ(cache.ReadRows(piece), PictureCacheStatus::kOk);
    const std::optional<PictureCache::Mark> mark = cache.Where();
    EXPECT_TRUE(mark.has_value());
    return mark.value_or(PictureCache::Mark{});
  };
  {
    // The picture stored again with other rows, in the same place: the cache
    // has opened the file again, for writing, so it looks at the header.
    FakeStorage storage;
    ASSERT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
    Gathering made(storage);
    Keep(made.cache, key, rows);
    made.cache.Settle();
    const PictureCache::Mark mark = markAfter(made.cache, 10);
    Keep(made.cache, key, RowsFor(key, 4));
    EXPECT_EQ(made.cache.Resume(key, mark, 0), PictureCacheStatus::kOther);
    // Or a mark that was made for another picture.
    const PictureCache::Mark later = markAfter(made.cache, 10);
    made.cache.Close();
    PictureKey other = key;
    other.sourceSize = 1;
    EXPECT_EQ(made.cache.Resume(other, later, 0), PictureCacheStatus::kOther);
    EXPECT_EQ(made.cache.Resume(key, later, 0), PictureCacheStatus::kOk);
  }
  {
    // While the file stays open, the check of the rows' checksum at the last
    // row finds it.
    FakeStorage storage;
    ASSERT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
    Gathering made(storage);
    Keep(made.cache, key, rows);
    const PictureCache::Mark mark = markAfter(made.cache, 10);
    Keep(made.cache, key, RowsFor(key, 4));
    Bytes read;
    EXPECT_EQ(ReadFrom(made.cache, key, mark, read), PictureCacheStatus::kDamaged);
    EXPECT_TRUE(There(made.cache, key));  // That unlists nothing: the picture there is another.
  }
  {
    // The file cut short, started over, or gone.
    FakeStorage storage;
    ASSERT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
    Gathering made(storage);
    Keep(made.cache, Numbered(9), RowsFor(Numbered(9)));
    Keep(made.cache, key, rows);
    const PictureCache::Mark mark = markAfter(made.cache, 10);
    made.cache.Close();
    File(storage).resize(File(storage).size() - 1);
    EXPECT_EQ(made.cache.Resume(key, mark, 0), PictureCacheStatus::kDamaged);
    made.cache.Use(kPath, 10, kOwner + 1);
    EXPECT_EQ(made.cache.Resume(key, mark, 0), PictureCacheStatus::kOther);
    Keep(made.cache, key, rows);
    EXPECT_EQ(made.cache.Resume(key, mark, 0), PictureCacheStatus::kDamaged);
    made.cache.Close();
    ASSERT_EQ(storage.Remove(kPath), bn::core::StorageStatus::kOk);
    EXPECT_EQ(made.cache.Resume(key, mark, 0), PictureCacheStatus::kMissing);
  }
  {
    // A row after the mark changed.
    FakeStorage storage;
    ASSERT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
    Gathering made(storage);
    Keep(made.cache, key, rows);
    const PictureCache::Mark mark = markAfter(made.cache, 10);
    File(storage)[kFirst + kSector + (30 * rowBytes)] ^= 0x10U;
    ASSERT_EQ(made.cache.Resume(key, mark, 3), PictureCacheStatus::kOk);
    Bytes rest((key.height - 10) * rowBytes);
    EXPECT_EQ(made.cache.ReadRows(rest), PictureCacheStatus::kDamaged);
    // A mark that cannot be: every row read already, or no picture there.
    PictureCache::Mark done = mark;
    done.rows = key.height;
    EXPECT_EQ(made.cache.Resume(key, done, 0), PictureCacheStatus::kMisused);
    EXPECT_EQ(made.cache.Resume(key, {}, 0), PictureCacheStatus::kDamaged);
  }
}

TEST(PictureCache, FindsAPictureNoMoreOnceItHasFoundItsRowsDamaged) {
  FakeStorage storage;
  ASSERT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
  Gathering made(storage);
  PictureCache& cache = made.cache;
  const Bytes rows = RowsFor(Key());
  Keep(cache, Sized(4), RowsFor(Sized(4)));
  Keep(cache, Key(), rows);
  const std::uint32_t at = cache.Stored().at;
  const std::size_t before = File(storage).size();
  cache.Settle();
  File(storage)[at + kSector + 3] ^= 0x10U;
  ASSERT_EQ(cache.BeginRead(Key()), PictureCacheStatus::kOk);
  const std::optional<PictureCache::Mark> mark = cache.Where();
  if (!mark) {
    FAIL() << "a read under way said nothing of where it stood";
  }
  Bytes read(rows.size());
  storage.written.clear();
  EXPECT_EQ(cache.ReadRows(read), PictureCacheStatus::kDamaged);
  // That took one write, of the header's sector.
  ASSERT_EQ(storage.written.size(), 1U);
  EXPECT_EQ(storage.written[0].offset, at);
  EXPECT_EQ(storage.written[0].size, kSector);
  EXPECT_EQ(cache.BeginRead(Key()), PictureCacheStatus::kDamaged);
  cache.Close();
  Gathering again(storage);  // As after a restart.
  EXPECT_EQ(again.cache.BeginRead(Key()), PictureCacheStatus::kDamaged);
  EXPECT_TRUE(There(again.cache, Sized(4)));  // The one before it in the list.
  again.cache.Close();

  // A caller with a mark for it reads the same rows as before, and the cache
  // writes nothing more.
  Bytes same;
  storage.written.clear();
  EXPECT_EQ(ReadFrom(cache, Key(), *mark, same), PictureCacheStatus::kDamaged);
  EXPECT_EQ(same, Bytes(read.begin(), read.end() - static_cast<std::ptrdiff_t>(PictureCache::RowBytesFor(Key()))));
  EXPECT_TRUE(storage.written.empty());

  // Stored again, it goes into its own place and is found there.
  Keep(cache, Key(), rows);
  Bytes back;
  EXPECT_EQ(ReadBack(cache, Key(), back), PictureCacheStatus::kOk);
  EXPECT_EQ(back, rows);
  EXPECT_EQ(File(storage).size(), before);
}

TEST(PictureCache, FindsTheDamageAgainWhereStorageFailsToUnlistThePicture) {
  FakeStorage storage;
  ASSERT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
  Gathering made(storage);
  Keep(made.cache, Key(), RowsFor(Key()));
  File(storage)[kFirst + kSector + 3] ^= 0x10U;
  storage.failWrites = bn::core::StorageStatus::kFailed;
  Bytes read;
  for (int time = 0; time < 2; ++time) {
    ASSERT_EQ(made.cache.BeginRead(Key()), PictureCacheStatus::kOk) << time;
    EXPECT_EQ(ReadBack(made.cache, Key(), read), PictureCacheStatus::kDamaged) << time;
    EXPECT_EQ(storage.OpenCount(), 0) << time;
  }
  storage.failWrites = bn::core::StorageStatus::kOk;
  EXPECT_EQ(ReadBack(made.cache, Key(), read), PictureCacheStatus::kDamaged);
  EXPECT_EQ(made.cache.BeginRead(Key()), PictureCacheStatus::kDamaged);
}

TEST(PictureCache, ReturnsAnUnlistedPictureOnlyToTheCallerThatStoredIt) {
  FakeStorage storage;
  ASSERT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
  Gathering made(storage);
  PictureCache& cache = made.cache;
  // The mark that Stored() returns reads a picture from its first row, listed
  // or not, without a search.
  for (const bool listed : {true, false}) {
    const PictureKey key = Sized(listed ? 4 : 5);
    Keep(cache, key, RowsFor(key), {}, listed);
    const PictureCache::Mark mark = cache.Stored();
    EXPECT_EQ(mark.rows, 0U);
    storage.reads.clear();
    Bytes read;
    EXPECT_EQ(ReadFrom(cache, key, mark, read), PictureCacheStatus::kOk) << listed;
    EXPECT_EQ(read, RowsFor(key)) << listed;
    EXPECT_EQ(storage.reads.size(), 1U) << listed;
    EXPECT_EQ(cache.BeginRead(key), listed ? PictureCacheStatus::kOk : PictureCacheStatus::kDamaged);
  }
  // Each time it is stored again, it goes into the same place.
  const std::size_t before = File(storage).size();
  Keep(cache, Sized(5), RowsFor(Sized(5), 1), {}, /*listed=*/false);
  Keep(cache, Sized(5), RowsFor(Sized(5), 2));
  EXPECT_EQ(File(storage).size(), before);
  Bytes read;
  EXPECT_EQ(ReadBack(cache, Sized(5), read), PictureCacheStatus::kOk);
  EXPECT_EQ(read, RowsFor(Sized(5), 2));
  EXPECT_TRUE(There(cache, Sized(4)));
}

TEST(PictureCache, StoresAPictureBesideAnUnlistedCopyOfItThatTheCallerKeeps) {
  // The same picture twice on a page, unlisted each time: the caller still
  // reads the first copy when it stores the second. The next visits to the page
  // write over those two.
  FakeStorage storage;
  ASSERT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
  Gathering made(storage);
  PictureCache& cache = made.cache;
  const PictureKey key = Key();
  for (std::uint8_t visit = 0; visit < 6; visit += 2) {
    Keep(cache, key, RowsFor(key, visit), {}, /*listed=*/false);
    const PictureCache::Mark first = cache.Stored();
    const std::uint32_t kept = first.at;
    Keep(cache, key, RowsFor(key, visit + 1), {&kept, 1}, /*listed=*/false);
    const PictureCache::Mark second = cache.Stored();
    EXPECT_NE(first.at, second.at);
    Bytes read;
    EXPECT_EQ(ReadFrom(cache, key, first, read), PictureCacheStatus::kOk);
    EXPECT_EQ(read, RowsFor(key, visit));
    EXPECT_EQ(ReadFrom(cache, key, second, read), PictureCacheStatus::kOk);
    EXPECT_EQ(read, RowsFor(key, visit + 1));
    EXPECT_EQ(File(storage).size(), kFirst + (4 * kSector));
  }
  // A search passes over an unlisted copy to a listed one before it.
  Keep(cache, key, RowsFor(key, 9), {}, /*listed=*/false);
  const std::uint32_t newer = std::max(cache.Stored().at, kFirst + std::uint32_t{2 * kSector});
  Keep(cache, key, RowsFor(key, 10), {&newer, 1});
  EXPECT_LT(cache.Stored().at, newer);
  Bytes read;
  EXPECT_EQ(ReadBack(cache, key, read), PictureCacheStatus::kOk);
  EXPECT_EQ(read, RowsFor(key, 10));
}

TEST(PictureCache, KeepsNothingInItsMemoryBeforeAPicturesFirstRows) {
  FakeStorage storage;
  ASSERT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
  Gathering gathering(storage);
  const PictureKey key = Key();
  const Bytes rows = RowsFor(key);
  // The caller uses the memory while no picture is open, and again once the
  // cache has begun one.
  std::ranges::fill(gathering.buffer, std::uint8_t{0xA5});
  ASSERT_EQ(gathering.cache.BeginWrite(key), PictureCacheStatus::kOk);
  std::ranges::fill(gathering.buffer, std::uint8_t{0x5A});
  ASSERT_EQ(gathering.cache.WriteRows(rows), PictureCacheStatus::kOk);
  ASSERT_EQ(gathering.cache.FinishWrite(), PictureCacheStatus::kOk);
  std::ranges::fill(gathering.buffer, std::uint8_t{0xA5});
  Bytes read;
  EXPECT_EQ(ReadBack(gathering.cache, key, read), PictureCacheStatus::kOk);
  EXPECT_EQ(read, rows);
}

TEST(PictureCache, ReportsAFailedRowWriteHoweverLateItFindsOut) {
  // The cache does not write rows as it receives them, so it finds out that a
  // card has failed, or is full, only when the memory is full or the picture is
  // finished.
  PictureKey key = Key();
  key.width = 480;
  key.height = 20;
  key.levels = 4;
  const Bytes rows = RowsFor(key);  // 2,400 bytes: more than the two sectors of memory.
  for (const bool lateFailure : {false, true}) {
    FakeStorage storage;
    ASSERT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
    Gathering made(storage);
    PictureCache& cache = made.cache;
    ASSERT_EQ(cache.BeginWrite(key), PictureCacheStatus::kOk);
    if (lateFailure) {
      // The first sectors are written; the rest fails at the end.
      ASSERT_EQ(cache.WriteRows(std::span(rows).first(1200)), PictureCacheStatus::kOk);
      ASSERT_EQ(cache.WriteRows(std::span(rows).subspan(1200)), PictureCacheStatus::kOk);
      storage.failWrites = bn::core::StorageStatus::kNoSpace;
      EXPECT_EQ(cache.FinishWrite(), PictureCacheStatus::kStoreFailed);
    } else {
      storage.failWrites = bn::core::StorageStatus::kNoSpace;
      EXPECT_EQ(cache.WriteRows(rows), PictureCacheStatus::kStoreFailed);
      EXPECT_EQ(cache.FinishWrite(), PictureCacheStatus::kMisused);  // No write is in progress now.
    }
    EXPECT_EQ(storage.OpenCount(), 0);
    storage.failWrites = bn::core::StorageStatus::kOk;
    EXPECT_FALSE(There(cache, key));
    Keep(cache, key, rows);
    EXPECT_TRUE(There(cache, key));
  }
}

TEST(PictureCache, NamesEachStatus) {
  EXPECT_STREQ(bn::draw::PictureCacheStatusName(PictureCacheStatus::kOk), "ok");
  EXPECT_STREQ(bn::draw::PictureCacheStatusName(PictureCacheStatus::kMissing), "missing");
  EXPECT_STREQ(bn::draw::PictureCacheStatusName(PictureCacheStatus::kOther), "other");
  EXPECT_STREQ(bn::draw::PictureCacheStatusName(PictureCacheStatus::kDamaged), "damaged");
  EXPECT_STREQ(bn::draw::PictureCacheStatusName(PictureCacheStatus::kStoreFailed), "store failed");
  EXPECT_STREQ(bn::draw::PictureCacheStatusName(PictureCacheStatus::kMisused), "misused");
}

}  // namespace
