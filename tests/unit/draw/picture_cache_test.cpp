#include "draw/picture_cache.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <vector>

#include "storage_fakes.h"

namespace {

using bn::draw::PictureCache;
using bn::draw::PictureCacheStatus;
using bn::draw::PictureKey;
using bn::test::FakeStorage;
using Bytes = std::vector<std::uint8_t>;

constexpr std::string_view kFolder = "/.pictures";

PictureKey Key() {
  return {.source = PictureKey::PathHash("/drawings/a.svg"),
          .sourceSize = 1234,
          .sourceModified = 56,
          .width = 13,
          .height = 5,
          .levels = 2,
          .turn = 1};
}

// A cache, and the memory that it gathers rows in: two sectors unless the test
// passes another size.
struct Gathering {
  explicit Gathering(FakeStorage& storage, std::size_t bytes = 2 * PictureCache::kSectorBytes)
      : buffer(bytes), cache(storage, kFolder) {
    cache.GatherIn(buffer);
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
void Keep(PictureCache& cache, const PictureKey& key, const Bytes& rows) {
  ASSERT_EQ(cache.BeginWrite(key), PictureCacheStatus::kOk);
  const std::size_t rowBytes = PictureCache::RowBytesFor(key);
  for (std::size_t at = 0; at < rows.size(); at += rowBytes) {
    ASSERT_EQ(cache.WriteRows(std::span(rows).subspan(at, rowBytes)), PictureCacheStatus::kOk);
  }
  ASSERT_EQ(cache.FinishWrite(), PictureCacheStatus::kOk);
}

// Reads the picture of `key` back in pieces of `rowsAtATime` rows. Returns the
// last status, and leaves the bytes read until then in `rows`.
PictureCacheStatus ReadBack(PictureCache& cache, const PictureKey& key, Bytes& rows, std::size_t rowsAtATime = 2) {
  rows.clear();
  PictureCacheStatus status = cache.BeginRead(key);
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

TEST(PictureCache, ReturnsThePictureItStored) {
  for (const std::uint16_t levels : {std::uint16_t{2}, std::uint16_t{4}, std::uint16_t{16}, std::uint16_t{256}}) {
    FakeStorage storage;
    ASSERT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
    Gathering made(storage);
    PictureCache& cache = made.cache;
    PictureKey key = Key();
    key.levels = levels;
    const Bytes rows = RowsFor(key);
    Keep(cache, key, rows);
    EXPECT_EQ(storage.OpenCount(), 0);
    for (const std::size_t atATime : {std::size_t{1}, std::size_t{2}, std::size_t{5}}) {
      Bytes read;
      EXPECT_EQ(ReadBack(cache, key, read, atATime), PictureCacheStatus::kOk) << levels;
      EXPECT_EQ(read, rows) << levels;
      EXPECT_EQ(storage.OpenCount(), 0);
    }
  }
}

TEST(PictureCache, CreatesItsFolderAndTheFoldersAboveItThatAreMissing) {
  FakeStorage storage;
  ASSERT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
  Bytes buffer(2 * PictureCache::kSectorBytes);
  PictureCache cache(storage, "/.reader/cache/pictures");
  cache.GatherIn(buffer);
  const PictureKey key = Key();
  const Bytes rows = RowsFor(key);
  Keep(cache, key, rows);
  EXPECT_TRUE(storage.entries.contains("/.reader"));
  EXPECT_TRUE(storage.entries.contains("/.reader/cache"));
  EXPECT_TRUE(storage.entries.contains("/.reader/cache/pictures"));
  Bytes read;
  EXPECT_EQ(ReadBack(cache, key, read), PictureCacheStatus::kOk);
  EXPECT_EQ(read, rows);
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

TEST(PictureCache, ReportsAMissingPicture) {
  FakeStorage storage;
  ASSERT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
  Gathering made(storage);
  PictureCache& cache = made.cache;
  Bytes read;
  EXPECT_EQ(ReadBack(cache, Key(), read), PictureCacheStatus::kMissing);
  EXPECT_EQ(storage.OpenCount(), 0);
}

TEST(PictureCache, ReturnsNoPictureForAKeyThatDiffersInAnyPart) {
  // A change to each part of the key: another file, the same file changed,
  // another size, other levels, turned differently. Where the changed key goes
  // into the same file, the cache finds another picture there; where it does
  // not, the cache finds none.
  FakeStorage storage;
  ASSERT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
  Gathering made(storage);
  PictureCache& cache = made.cache;
  Keep(cache, Key(), RowsFor(Key()));
  std::vector<PictureKey> others(7, Key());
  others[0].source = PictureKey::PathHash("/drawings/b.svg");
  others[1].sourceSize = 1235;
  others[2].sourceModified = 57;
  others[3].width = 14;
  others[4].height = 6;
  others[5].levels = 4;
  others[6].turn = 3;
  for (const PictureKey& other : others) {
    Bytes read;
    const PictureCacheStatus status = ReadBack(cache, other, read);
    EXPECT_TRUE(status == PictureCacheStatus::kOther || status == PictureCacheStatus::kMissing)
        << bn::draw::PictureCacheStatusName(status);
    EXPECT_TRUE(read.empty());
  }
  Bytes read;
  EXPECT_EQ(ReadBack(cache, Key(), read), PictureCacheStatus::kOk);
}

TEST(PictureCache, StoresAtMostItsSlotsAndANewPictureReplacesAnOldOne) {
  FakeStorage storage;
  ASSERT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
  Gathering made(storage);
  PictureCache& cache = made.cache;
  std::vector<PictureKey> keys;
  for (std::uint32_t at = 0; at < 3 * PictureCache::kSlots; ++at) {
    PictureKey key = Key();
    key.source = PictureKey::PathHash("/drawings/" + std::to_string(at) + ".svg");
    keys.push_back(key);
    Keep(cache, key, RowsFor(key, static_cast<std::uint8_t>(at)));
  }
  std::size_t files = 0;
  for (const auto& [path, entry] : storage.entries) {
    files += path.starts_with(std::string(kFolder) + "/") ? 1 : 0;
  }
  EXPECT_LE(files, PictureCache::kSlots);
  // The last picture is in the cache, and every picture the cache returns is
  // the one stored under its key.
  std::size_t found = 0;
  for (std::uint32_t at = 0; at < keys.size(); ++at) {
    Bytes read;
    const PictureCacheStatus status = ReadBack(cache, keys[at], read);
    if (status == PictureCacheStatus::kOk) {
      ++found;
      EXPECT_EQ(read, RowsFor(keys[at], static_cast<std::uint8_t>(at)));
    } else {
      EXPECT_EQ(status, PictureCacheStatus::kOther);
    }
  }
  EXPECT_EQ(found, files);
  Bytes read;
  EXPECT_EQ(ReadBack(cache, keys.back(), read), PictureCacheStatus::kOk);
}

// Returns the file that the picture of `key` goes into when the cache is empty.
std::string FileFor(const PictureKey& key) {
  FakeStorage storage;
  EXPECT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
  Gathering made(storage);
  PictureCache& cache = made.cache;
  Keep(cache, key, RowsFor(key));
  for (const auto& [path, entry] : storage.entries) {
    if (path.starts_with(std::string(kFolder) + "/")) {
      return path;
    }
  }
  return {};
}

// Returns `count` keys with the same home as `first`, including `first`.
std::vector<PictureKey> KeysOfOneHome(const PictureKey& first, std::size_t count) {
  // An empty cache stores a picture in its home, so keys with one home then go
  // into the same file.
  const std::string file = FileFor(first);
  std::vector<PictureKey> keys = {first};
  for (int at = 0; keys.size() < count && at < 100000; ++at) {
    PictureKey key = first;
    key.source = PictureKey::PathHash("/drawings/" + std::to_string(at) + ".svg");
    if (FileFor(key) == file) {
      keys.push_back(key);
    }
  }
  EXPECT_EQ(keys.size(), count);
  return keys;
}

// Returns whether the picture of `key` can be read from the cache.
bool There(PictureCache& cache, const PictureKey& key) {
  Bytes read;
  return ReadBack(cache, key, read) == PictureCacheStatus::kOk;
}

TEST(PictureCache, DiscardingOneSourceLeavesLaterCollisionsReadable) {
  FakeStorage storage;
  ASSERT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
  Gathering made(storage);
  const auto keys = KeysOfOneHome(Key(), 3);
  ASSERT_EQ(keys.size(), 3U);
  Keep(made.cache, keys[0], RowsFor(keys[0]));
  Keep(made.cache, keys[1], RowsFor(keys[1]));
  ASSERT_EQ(made.cache.DiscardSources(keys[0].source, keys[0].source), PictureCacheStatus::kOk);
  EXPECT_FALSE(There(made.cache, keys[0]));
  EXPECT_TRUE(There(made.cache, keys[1]));
  Keep(made.cache, keys[2], RowsFor(keys[2]));
  EXPECT_TRUE(There(made.cache, keys[1]));
  EXPECT_TRUE(There(made.cache, keys[2]));
}

TEST(PictureCache, KeepsEveryPictureWithOneHomeWhilePlacesRemain) {
  FakeStorage storage;
  ASSERT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
  Gathering made(storage);
  PictureCache& cache = made.cache;
  const std::vector<PictureKey> keys = KeysOfOneHome(Key(), PictureCache::kPlaces);
  ASSERT_EQ(keys.size(), PictureCache::kPlaces);
  for (std::size_t at = 0; at < keys.size(); ++at) {
    Keep(cache, keys[at], RowsFor(keys[at], static_cast<std::uint8_t>(at)));
  }
  for (std::size_t at = 0; at < keys.size(); ++at) {
    Bytes read;
    EXPECT_EQ(ReadBack(cache, keys[at], read), PictureCacheStatus::kOk) << at;
    EXPECT_EQ(read, RowsFor(keys[at], static_cast<std::uint8_t>(at))) << at;
  }
  // A picture stored again goes into its own place, not another picture's.
  Keep(cache, keys[0], RowsFor(keys[0], 99));
  for (std::size_t at = 0; at < keys.size(); ++at) {
    Bytes read;
    EXPECT_EQ(ReadBack(cache, keys[at], read), PictureCacheStatus::kOk) << at;
    EXPECT_EQ(read, RowsFor(keys[at], static_cast<std::uint8_t>(at == 0 ? 99 : at))) << at;
  }
}

TEST(PictureCache, ReplacesOnlyPicturesTheCallerNoLongerNeeds) {
  FakeStorage storage;
  ASSERT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
  Gathering made(storage);
  PictureCache& cache = made.cache;
  const std::vector<PictureKey> keys = KeysOfOneHome(Key(), PictureCache::kPlaces + 1);
  ASSERT_EQ(keys.size(), PictureCache::kPlaces + 1);
  std::vector<const PictureKey*> keep;
  for (std::size_t i = 0; i < PictureCache::kPlaces; ++i) {
    Keep(cache, keys[i], RowsFor(keys[i]));
    keep.push_back(&keys[i]);
  }
  EXPECT_EQ(cache.BeginWrite(keys.back(), keep), PictureCacheStatus::kStoreFailed);
  for (const PictureKey* key : keep) {
    EXPECT_TRUE(There(cache, *key));
  }
  keep.resize(2);
  ASSERT_EQ(cache.BeginWrite(keys.back(), keep), PictureCacheStatus::kOk);
  ASSERT_EQ(cache.WriteRows(RowsFor(keys.back())), PictureCacheStatus::kOk);
  ASSERT_EQ(cache.FinishWrite(), PictureCacheStatus::kOk);
  EXPECT_TRUE(There(cache, keys[0]));
  EXPECT_TRUE(There(cache, keys[1]));
  EXPECT_FALSE(There(cache, keys[2]));
  EXPECT_TRUE(There(cache, keys.back()));
}

TEST(PictureCache, ReplacesThePictureItStoredLongestAgo) {
  FakeStorage storage;
  ASSERT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
  Gathering made(storage);
  PictureCache& cache = made.cache;
  const std::vector<PictureKey> keys = KeysOfOneHome(Key(), PictureCache::kPlaces + 2);
  ASSERT_EQ(keys.size(), PictureCache::kPlaces + 2);
  for (std::size_t at = 0; at < PictureCache::kPlaces; ++at) {
    Keep(cache, keys[at], RowsFor(keys[at]));
  }
  Keep(cache, keys[PictureCache::kPlaces], RowsFor(keys[PictureCache::kPlaces]));  // In place of the first,
  EXPECT_FALSE(There(cache, keys[0]));
  EXPECT_TRUE(There(cache, keys[1]));
  Keep(cache, keys[PictureCache::kPlaces + 1], RowsFor(keys[PictureCache::kPlaces + 1]));  // then of the second,
  EXPECT_FALSE(There(cache, keys[1]));
  EXPECT_TRUE(There(cache, keys[2]));
  Keep(cache, keys[0], RowsFor(keys[0]));  // then of the third.
  EXPECT_FALSE(There(cache, keys[2]));
  for (std::size_t at = 3; at < keys.size(); ++at) {
    EXPECT_TRUE(There(cache, keys[at])) << at;
  }
  EXPECT_TRUE(There(cache, keys[0]));
  // And a cache that has only just started does the same.
  Gathering again(storage);
  PictureCache& later = again.cache;
  Keep(later, keys[1], RowsFor(keys[1]));  // In place of the fourth.
  EXPECT_FALSE(There(later, keys[3]));
  EXPECT_TRUE(There(later, keys[1]));
  EXPECT_TRUE(There(later, keys[4]));
}

// Returns the file `places` after `file` in the cache, where the last file is
// followed by the first.
std::string FileAfter(const std::string& file, std::size_t places) {
  const std::size_t slot = std::stoul(file.substr(file.size() - 2), nullptr, 16);
  constexpr std::string_view kDigits = "0123456789abcdef";
  const std::size_t other = (slot + places) % PictureCache::kSlots;
  return file.substr(0, file.size() - 2) + kDigits[other / 16] + kDigits[other % 16];
}

// Returns `count` keys whose home is `file`.
std::vector<PictureKey> KeysWithHome(const std::string& file, std::size_t count) {
  std::vector<PictureKey> keys;
  for (int at = 0; keys.size() < count && at < 100000; ++at) {
    PictureKey key = Key();
    key.source = PictureKey::PathHash("/pictures/" + std::to_string(at) + ".png");
    if (FileFor(key) == file) {
      keys.push_back(key);
    }
  }
  EXPECT_EQ(keys.size(), count);
  return keys;
}

TEST(PictureCache, APictureStoredAfterARestartIsLaterThanEveryPictureStoredBefore) {
  // Seven pictures whose last place is the home of another picture, each
  // stored twice, so that the cache has stored fourteen pictures.
  FakeStorage storage;
  ASSERT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
  const std::string home = FileFor(Key());
  const std::vector<PictureKey> old =
      KeysWithHome(FileAfter(home, PictureCache::kSlots - (PictureCache::kPlaces - 1)), PictureCache::kPlaces);
  ASSERT_EQ(old.size(), PictureCache::kPlaces);
  {
    Gathering made(storage);
    for (int round = 0; round < 2; ++round) {
      for (std::size_t at = 0; at + 1 < PictureCache::kPlaces; ++at) {
        Keep(made.cache, old[at], RowsFor(old[at]));
      }
    }
    EXPECT_FALSE(storage.Has(home));
  }
  // A cache that has only just started stores the other picture. Looking for
  // a place for it, the cache reads no file: the picture's home is empty.
  Gathering again(storage);
  PictureCache& cache = again.cache;
  Keep(cache, Key(), RowsFor(Key()));
  EXPECT_TRUE(storage.Has(home));
  // An eighth picture for the seven's places, which are now full, replaces
  // the first of the seven, not the picture stored last.
  Keep(cache, old.back(), RowsFor(old.back()));
  EXPECT_TRUE(There(cache, Key()));
  EXPECT_FALSE(There(cache, old[0]));
  for (std::size_t at = 1; at < old.size(); ++at) {
    EXPECT_TRUE(There(cache, old[at])) << at;
  }
}

TEST(PictureCache, ReadsEveryFilesHeaderOnceBeforeItFirstStoresAPicture) {
  FakeStorage storage;
  ASSERT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
  std::vector<PictureKey> keys;
  for (std::uint32_t at = 0; at < 20; ++at) {
    PictureKey key = Key();
    key.source = PictureKey::PathHash("/drawings/" + std::to_string(at) + ".svg");
    keys.push_back(key);
  }
  {
    // In a folder that the cache makes, there is no header to read.
    Gathering made(storage);
    ASSERT_EQ(made.cache.BeginWrite(keys[0]), PictureCacheStatus::kOk);
    EXPECT_TRUE(storage.reads.empty());
    made.cache.Close();
    for (const PictureKey& key : keys) {
      Keep(made.cache, key, RowsFor(key));
    }
  }
  // A cache that has only just started reads the header of every file, and
  // those of the picture's places as far as the picture. While storage fails
  // for any of them, it does so again before the next picture.
  Gathering again(storage);
  PictureCache& cache = again.cache;
  storage.failReads = true;
  ASSERT_EQ(cache.BeginWrite(Key()), PictureCacheStatus::kOk);
  cache.Close();
  storage.failReads = false;
  std::set<std::string> files;
  for (const auto& [path, entry] : storage.entries) {
    if (path.starts_with(std::string(kFolder) + "/")) {
      files.insert(path);
    }
  }
  ASSERT_GT(files.size(), PictureCache::kPlaces);
  storage.reads.clear();
  ASSERT_EQ(cache.BeginWrite(keys[0]), PictureCacheStatus::kOk);
  std::set<std::string> looked;
  for (const FakeStorage::ReadCall& read : storage.reads) {
    EXPECT_EQ(read.offset, 0U);
    EXPECT_EQ(read.size, PictureCache::kHeaderBytes);
    looked.insert(read.path);
  }
  EXPECT_EQ(looked, files);
  EXPECT_GT(storage.reads.size(), files.size());
  EXPECT_LE(storage.reads.size(), files.size() + PictureCache::kPlaces);
  cache.Close();
  EXPECT_EQ(storage.OpenCount(), 0);
  // After that, it reads only the headers of a picture's places.
  for (const PictureKey& key : {keys[0], keys[7], Key()}) {
    storage.reads.clear();
    ASSERT_EQ(cache.BeginWrite(key), PictureCacheStatus::kOk);
    EXPECT_LE(storage.reads.size(), PictureCache::kPlaces);
    cache.Close();
  }
}

TEST(PictureCache, StopsReadingEveryFilesHeaderAtTheFirstThatStorageFailsFor) {
  FakeStorage storage;
  ASSERT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
  std::vector<PictureKey> keys;
  for (std::uint32_t at = 0; at < 20; ++at) {
    PictureKey key = Key();
    key.source = PictureKey::PathHash("/drawings/" + std::to_string(at) + ".svg");
    keys.push_back(key);
  }
  {
    Gathering made(storage);
    for (const PictureKey& key : keys) {
      Keep(made.cache, key, RowsFor(key));
    }
  }
  std::set<std::string> files;
  for (const auto& [path, entry] : storage.entries) {
    if (path.starts_with(std::string(kFolder) + "/")) {
      files.insert(path);
    }
  }
  ASSERT_GT(files.size(), 3 + PictureCache::kPlaces);
  // A cache that has only just started, on a card whose third read fails:
  // the cache reads two headers and the one that fails, and then only the
  // headers of the picture's places.
  Gathering again(storage);
  PictureCache& cache = again.cache;
  storage.failReadAfter = 2;
  storage.reads.clear();
  ASSERT_EQ(cache.BeginWrite(Key()), PictureCacheStatus::kOk);
  cache.Close();
  EXPECT_EQ(storage.readsFailed, 1);
  EXPECT_GE(storage.reads.size(), 3U);
  EXPECT_LE(storage.reads.size(), 3 + PictureCache::kPlaces);
  // It reads every header before the next picture, the one just stored
  // among them.
  storage.reads.clear();
  ASSERT_EQ(cache.BeginWrite(keys[0]), PictureCacheStatus::kOk);
  cache.Close();
  std::set<std::string> looked;
  for (const FakeStorage::ReadCall& read : storage.reads) {
    looked.insert(read.path);
  }
  for (const std::string& file : files) {
    EXPECT_TRUE(looked.contains(file)) << file;
  }
  EXPECT_EQ(storage.OpenCount(), 0);
}

TEST(PictureCache, ReusesAFileWithNoCompletePictureFirst) {
  FakeStorage storage;
  ASSERT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
  Gathering made(storage);
  PictureCache& cache = made.cache;
  const std::vector<PictureKey> keys = KeysOfOneHome(Key(), PictureCache::kPlaces + 1);
  ASSERT_EQ(keys.size(), PictureCache::kPlaces + 1);
  for (std::size_t at = 0; at < PictureCache::kPlaces; ++at) {
    Keep(cache, keys[at], RowsFor(keys[at]));
  }
  // The last picture stored again, and abandoned partway: its file has no
  // header.
  const PictureKey& halfKept = keys[PictureCache::kPlaces - 1];
  const Bytes rows = RowsFor(halfKept);
  ASSERT_EQ(cache.BeginWrite(halfKept), PictureCacheStatus::kOk);
  ASSERT_EQ(cache.WriteRows(std::span(rows).first(PictureCache::RowBytesFor(halfKept))), PictureCacheStatus::kOk);
  cache.Close();
  Bytes read;
  EXPECT_EQ(ReadBack(cache, halfKept, read), PictureCacheStatus::kDamaged);
  // The next picture goes into its place, not the place of the picture stored
  // longest ago.
  Keep(cache, keys[PictureCache::kPlaces], RowsFor(keys[PictureCache::kPlaces]));
  for (std::size_t at = 0; at + 1 < PictureCache::kPlaces; ++at) {
    EXPECT_TRUE(There(cache, keys[at])) << at;
  }
  EXPECT_TRUE(There(cache, keys[PictureCache::kPlaces]));
  EXPECT_EQ(ReadBack(cache, halfKept, read), PictureCacheStatus::kOther);
}

TEST(PictureCache, ReportsAnUnfinishedPictureAsDamaged) {
  // Abandoned after some rows, as after a button press or a power loss: the
  // file has no header.
  FakeStorage storage;
  ASSERT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
  Gathering made(storage);
  PictureCache& cache = made.cache;
  const Bytes rows = RowsFor(Key());
  ASSERT_EQ(cache.BeginWrite(Key()), PictureCacheStatus::kOk);
  ASSERT_EQ(cache.WriteRows(std::span(rows).first(2 * PictureCache::RowBytesFor(Key()))), PictureCacheStatus::kOk);
  cache.Close();
  EXPECT_EQ(storage.OpenCount(), 0);
  Bytes read;
  EXPECT_EQ(ReadBack(cache, Key(), read), PictureCacheStatus::kDamaged);
}

TEST(PictureCache, ReportsAFileThatDiffersFromWhatItWroteAsDamaged) {
  const Bytes rows = RowsFor(Key());
  struct Harm {
    const char* what;
    std::size_t at;  // A byte changed, or
    bool cut;        // the file cut short there.
  };
  for (const Harm harm :
       {Harm{.what = "magic", .at = 0, .cut = false}, Harm{.what = "version", .at = 4, .cut = false},
        Harm{.what = "a row's checksum", .at = 33, .cut = false},
        Harm{.what = "when it was kept", .at = 37, .cut = false},
        Harm{.what = "the header's checksum", .at = 41, .cut = false},
        Harm{.what = "the first row", .at = PictureCache::kHeaderBytes, .cut = false},
        Harm{.what = "the last row", .at = PictureCache::kHeaderBytes + rows.size() - 1, .cut = false},
        Harm{.what = "cut in the header", .at = 30, .cut = true},
        Harm{.what = "cut at the header's end", .at = PictureCache::kHeaderBytes, .cut = true},
        Harm{.what = "cut in the rows", .at = PictureCache::kHeaderBytes + 6, .cut = true}}) {
    FakeStorage storage;
    ASSERT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
    Gathering made(storage);
    PictureCache& cache = made.cache;
    Keep(cache, Key(), rows);
    for (auto& [path, entry] : storage.entries) {
      if (path.starts_with(std::string(kFolder) + "/")) {
        if (harm.cut) {
          entry.data.resize(harm.at);
        } else {
          entry.data[harm.at] ^= 0x10U;
        }
      }
    }
    Bytes read;
    EXPECT_EQ(ReadBack(cache, Key(), read), PictureCacheStatus::kDamaged) << harm.what;
    EXPECT_EQ(storage.OpenCount(), 0) << harm.what;
  }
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
  EXPECT_EQ(storage.OpenCount(), 0);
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
  EXPECT_EQ(storage.OpenCount(), 0);
}

TEST(PictureCache, ReportsAFileOfAnyOtherLengthAsDamagedBeforeReadingARow) {
  // The header is whole and describes the picture, so the cache knows the
  // file's length before the caller requests any rows.
  const Bytes rows = RowsFor(Key());
  for (const std::ptrdiff_t change : {std::ptrdiff_t{-1}, std::ptrdiff_t{1}, std::ptrdiff_t{-6}, std::ptrdiff_t{700}}) {
    FakeStorage storage;
    ASSERT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
    Gathering made(storage);
    PictureCache& cache = made.cache;
    Keep(cache, Key(), rows);
    for (auto& [path, entry] : storage.entries) {
      if (path.starts_with(std::string(kFolder) + "/")) {
        entry.data.resize(static_cast<std::size_t>(static_cast<std::ptrdiff_t>(entry.data.size()) + change));
      }
    }
    EXPECT_EQ(cache.BeginRead(Key()), PictureCacheStatus::kDamaged) << change;
    EXPECT_EQ(storage.OpenCount(), 0) << change;
  }
}

TEST(PictureCache, ReportsAFileThatShrinksDuringAReadAsDamagedAtOnce) {
  // Storage that returns fewer bytes than the file was found to hold: the cache
  // reports it at that read, and returns none of the memory's earlier contents
  // as rows.
  FakeStorage storage;
  ASSERT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
  Gathering made(storage);
  PictureCache& cache = made.cache;
  const Bytes rows = RowsFor(Key());
  Keep(cache, Key(), rows);
  ASSERT_EQ(cache.BeginRead(Key()), PictureCacheStatus::kOk);
  for (auto& [path, entry] : storage.entries) {
    if (path.starts_with(std::string(kFolder) + "/")) {
      entry.data.resize(entry.data.size() - 3);
    }
  }
  Bytes row(PictureCache::RowBytesFor(Key()), 0xEE);
  EXPECT_EQ(cache.ReadRows(row), PictureCacheStatus::kDamaged);
  EXPECT_EQ(storage.OpenCount(), 0);
}

TEST(PictureCache, TreatsAFileCutShortInTheHeadersSectorAsHoldingNoCompletePicture) {
  // All of the header's fields are there, and its checksum is right, but the
  // header's sector is incomplete, which no file that the cache finished can
  // be. The cache writes over this file first, like any other file that holds
  // nothing whole.
  FakeStorage storage;
  ASSERT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
  Gathering made(storage);
  PictureCache& cache = made.cache;
  const std::vector<PictureKey> keys = KeysOfOneHome(Key(), PictureCache::kPlaces + 1);
  ASSERT_EQ(keys.size(), PictureCache::kPlaces + 1);
  std::set<std::string> before;
  for (std::size_t at = 0; at < PictureCache::kPlaces; ++at) {
    if (at + 1 == PictureCache::kPlaces) {
      for (const auto& [path, entry] : storage.entries) {
        before.insert(path);
      }
    }
    Keep(cache, keys[at], RowsFor(keys[at]));
  }
  const PictureKey& cut = keys[PictureCache::kPlaces - 1];
  std::size_t found = 0;
  for (auto& [path, entry] : storage.entries) {
    if (!before.contains(path)) {
      ASSERT_GT(entry.data.size(), PictureCache::kHeaderBytes);
      entry.data.resize(100);
      ++found;
    }
  }
  ASSERT_EQ(found, 1U);
  Bytes read;
  EXPECT_EQ(ReadBack(cache, cut, read), PictureCacheStatus::kDamaged);
  // The next picture goes into its place, not the place of the picture stored
  // longest ago.
  Keep(cache, keys[PictureCache::kPlaces], RowsFor(keys[PictureCache::kPlaces]));
  for (std::size_t at = 0; at + 1 < PictureCache::kPlaces; ++at) {
    EXPECT_TRUE(There(cache, keys[at])) << at;
  }
  EXPECT_TRUE(There(cache, keys[PictureCache::kPlaces]));
  EXPECT_EQ(ReadBack(cache, cut, read), PictureCacheStatus::kOther);
}

TEST(PictureCache, FillsTheRestOfTheHeadersSectorWithZeros) {
  // The cache writes the header from the memory that it gathered the rows in,
  // and the part of the header's sector that the header does not use is zeros:
  // a file has the same bytes whatever that memory held before.
  PictureKey key = Key();
  key.width = 480;
  key.height = 40;
  key.levels = 4;
  for (const std::size_t memory : {PictureCache::kSectorBytes, std::size_t{4096}}) {
    FakeStorage storage;
    ASSERT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
    Gathering made(storage, memory);
    std::fill(made.buffer.begin(), made.buffer.end(), std::uint8_t{0xEE});
    Keep(made.cache, key, RowsFor(key, 1));
    std::size_t files = 0;
    for (const auto& [path, entry] : storage.entries) {
      if (path.starts_with(std::string(kFolder) + "/")) {
        ++files;
        ASSERT_GT(entry.data.size(), PictureCache::kHeaderBytes);
        const auto rest = std::span(entry.data).subspan(44, PictureCache::kHeaderBytes - 44);
        EXPECT_TRUE(std::all_of(rest.begin(), rest.end(), [](std::uint8_t byte) { return byte == 0; })) << memory;
        // And the header's own bytes are not all zeros.
        EXPECT_EQ(entry.data[0], 'B');
      }
    }
    EXPECT_EQ(files, 1U);
  }
}

TEST(PictureCache, ReadsAndWritesWholeSectorsStartingAtSectorBoundaries) {
  // A write that begins or ends partway through a sector costs a card a read of
  // that sector and a write of all of it. So whatever pieces the rows arrive
  // in, the cache writes them to storage as many whole sectors at a time as it
  // has memory for, beginning each write where a sector begins, and only the
  // last of the rows may end partway through a sector. The test passes a page
  // of the panel in four levels a band at a time, a row at a time and all at
  // once, to caches with a sector of memory, with eight, with a size that is
  // not a whole number of sectors, and with more than the picture. It also
  // passes a picture whose rows are 13 bytes, which, passed a row at a time,
  // end at every position in a sector, including one byte short of the
  // sector's end and one byte short of the memory's end.
  struct Page {
    std::uint16_t width;
    std::uint16_t height;
    std::uint16_t levels;
    std::size_t rowBytes;
  };
  const std::size_t sector = PictureCache::kSectorBytes;
  for (const Page page : {Page{.width = 480, .height = 800, .levels = 4, .rowBytes = 120},
                          Page{.width = 100, .height = 700, .levels = 2, .rowBytes = 13}}) {
    PictureKey key = Key();
    key.width = page.width;
    key.height = page.height;
    key.levels = page.levels;
    const std::size_t rowBytes = PictureCache::RowBytesFor(key);
    ASSERT_EQ(rowBytes, page.rowBytes);
    const Bytes rows = RowsFor(key);
    for (const std::size_t memory : {sector, std::size_t{4096}, std::size_t{4500}, std::size_t{200000}}) {
      const std::size_t used = memory - (memory % sector);
      for (const std::size_t rowsAtATime : {std::size_t{26}, std::size_t{1}, std::size_t{800}}) {
        FakeStorage storage;
        ASSERT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
        Gathering made(storage, memory);
        PictureCache& cache = made.cache;
        ASSERT_EQ(cache.BeginWrite(key), PictureCacheStatus::kOk);
        for (std::size_t at = 0; at < rows.size(); at += rowsAtATime * rowBytes) {
          const std::size_t count = std::min(rowsAtATime * rowBytes, rows.size() - at);
          ASSERT_EQ(cache.WriteRows(std::span(rows).subspan(at, count)), PictureCacheStatus::kOk);
        }
        ASSERT_EQ(cache.FinishWrite(), PictureCacheStatus::kOk);

        // The header's sector, empty; the rows; the header's sector again.
        const std::size_t rowWrites = (rows.size() + used - 1) / used;
        ASSERT_EQ(storage.written.size(), rowWrites + 2)
            << memory << " of memory, " << rowsAtATime << " rows at a time";
        EXPECT_EQ(storage.written.front().offset, 0U);
        EXPECT_EQ(storage.written.front().size, sector);
        EXPECT_EQ(storage.written.back().offset, 0U);
        EXPECT_EQ(storage.written.back().size, sector);
        for (std::size_t write = 1; write <= rowWrites; ++write) {
          const FakeStorage::ReadCall& call = storage.written[write];
          EXPECT_EQ(call.offset, sector + ((write - 1) * used)) << "write " << write;
          EXPECT_EQ(call.offset % sector, 0U) << "write " << write;
          if (write < rowWrites) {
            EXPECT_EQ(call.size, used) << "write " << write;
          } else {
            EXPECT_EQ(call.size, rows.size() - ((rowWrites - 1) * used)) << "the last write";
          }
        }

        // And read back the same way: the header's sector, then the rows.
        storage.reads.clear();
        Bytes read;
        ASSERT_EQ(ReadBack(cache, key, read, rowsAtATime), PictureCacheStatus::kOk);
        EXPECT_TRUE(read == rows);
        ASSERT_EQ(storage.reads.size(), rowWrites + 1) << memory << " of memory, " << rowsAtATime << " rows at a time";
        EXPECT_EQ(storage.reads.front().offset, 0U);
        EXPECT_EQ(storage.reads.front().size, sector);
        for (std::size_t call = 1; call <= rowWrites; ++call) {
          EXPECT_EQ(storage.reads[call].offset, sector + ((call - 1) * used)) << "read " << call;
          EXPECT_EQ(storage.reads[call].size, call < rowWrites ? used : rows.size() - ((rowWrites - 1) * used));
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
  Keep(cache, two, twoRows);
  EXPECT_FALSE(cache.Where().has_value());

  const std::size_t sector = PictureCache::kSectorBytes;
  constexpr std::size_t kBand = 16;
  std::optional<PictureCache::Mark> marks[2];
  Bytes back[2];
  const PictureKey keys[2] = {one, two};
  storage.reads.clear();
  for (std::size_t band = 0; band * kBand < one.height; ++band) {
    for (std::size_t which = 0; which < 2; ++which) {
      const std::size_t before = storage.reads.size();
      if (const std::optional<PictureCache::Mark> mark = marks[which]) {
        ASSERT_EQ(cache.Resume(keys[which], *mark, kBand), PictureCacheStatus::kOk) << band;
        EXPECT_EQ(cache.Rows(), mark->rows);
      } else {
        ASSERT_EQ(cache.BeginRead(keys[which]), PictureCacheStatus::kOk) << band;
      }
      const std::size_t rows = std::min<std::size_t>(kBand, one.height - cache.Rows());
      for (std::size_t row = 0; row < rows; ++row) {
        Bytes piece(rowBytes);
        ASSERT_EQ(cache.ReadRows(piece), PictureCacheStatus::kOk) << band;
        back[which].insert(back[which].end(), piece.begin(), piece.end());
      }
      // Each visit reads the header's sector, and then the rows from the
      // start of the sector that holds the first of them. A resumed visit
      // reads only the whole sectors that hold its rows, in one read.
      ASSERT_GE(storage.reads.size(), before + 2);
      EXPECT_EQ(storage.reads[before].offset, 0U);
      for (std::size_t call = before + 1; call < storage.reads.size(); ++call) {
        EXPECT_EQ(storage.reads[call].offset % sector, 0U) << band;
        EXPECT_LE(storage.reads[call].size, made.buffer.size()) << band;
      }
      const std::size_t first = PictureCache::kHeaderBytes + (band * kBand * rowBytes);
      const std::size_t start = first - (first % sector);
      EXPECT_EQ(storage.reads[before + 1].offset, start) << band;
      if (band > 0) {
        const std::size_t stop = std::min(first + (rows * rowBytes), PictureCache::kHeaderBytes + oneRows.size());
        const std::size_t whole = std::min<std::size_t>(((stop - start + sector - 1) / sector) * sector,
                                                        PictureCache::kHeaderBytes + oneRows.size() - start);
        EXPECT_EQ(storage.reads.size(), before + 2) << band;
        EXPECT_EQ(storage.reads[before + 1].size, whole) << band;
      }
      marks[which] = cache.Where();
      EXPECT_EQ(marks[which].has_value(), cache.Rows() < one.height) << band;
    }
  }
  EXPECT_TRUE(back[0] == oneRows);
  EXPECT_TRUE(back[1] == twoRows);
  EXPECT_EQ(storage.OpenCount(), 0);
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
  // The header's sector; the sector that holds the next two rows; then as
  // much as the memory holds, and the rest.
  const std::size_t sector = PictureCache::kSectorBytes;
  const std::size_t end = PictureCache::kHeaderBytes + rows.size();
  ASSERT_GE(storage.reads.size(), 4U);
  EXPECT_EQ(storage.reads[1].offset, sector);
  EXPECT_EQ(storage.reads[1].size, sector);
  for (std::size_t call = 2; call < storage.reads.size(); ++call) {
    const FakeStorage::ReadCall& read = storage.reads[call];
    EXPECT_EQ(read.size, std::min(made.buffer.size(), end - read.offset)) << "read " << call;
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
    cache.Close();
    EXPECT_TRUE(mark.has_value());
    return mark.value_or(PictureCache::Mark{});
  };
  {
    // The picture stored again with other rows: the same key, another
    // checksum of its rows.
    FakeStorage storage;
    ASSERT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
    Gathering made(storage);
    Keep(made.cache, key, rows);
    const PictureCache::Mark mark = markAfter(made.cache, 10);
    Keep(made.cache, key, RowsFor(key, 4));
    EXPECT_EQ(made.cache.Resume(key, mark, 0), PictureCacheStatus::kOther);
    EXPECT_EQ(storage.OpenCount(), 0);
    // A mark taken for another key: the cache looks among that key's places,
    // where no file is.
    PictureKey other = key;
    other.sourceSize = 1;
    EXPECT_EQ(made.cache.Resume(other, markAfter(made.cache, 10), 0), PictureCacheStatus::kMissing);
  }
  {
    // The file cut short, or gone.
    FakeStorage storage;
    ASSERT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
    Gathering made(storage);
    Keep(made.cache, key, rows);
    const PictureCache::Mark mark = markAfter(made.cache, 10);
    for (auto& [path, entry] : storage.entries) {
      if (path.starts_with(std::string(kFolder) + "/")) {
        entry.data.resize(entry.data.size() - 1);
      }
    }
    EXPECT_EQ(made.cache.Resume(key, mark, 0), PictureCacheStatus::kDamaged);
    for (auto& [path, entry] : storage.entries) {
      if (path.starts_with(std::string(kFolder) + "/")) {
        entry.data.resize(PictureCache::kHeaderBytes - 1);
      }
    }
    EXPECT_EQ(made.cache.Resume(key, mark, 0), PictureCacheStatus::kDamaged);
    EXPECT_EQ(storage.OpenCount(), 0);
  }
  {
    // A row after the mark changed: the check of the rows' checksum at the
    // last row finds it.
    FakeStorage storage;
    ASSERT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
    Gathering made(storage);
    Keep(made.cache, key, rows);
    const PictureCache::Mark mark = markAfter(made.cache, 10);
    for (auto& [path, entry] : storage.entries) {
      if (path.starts_with(std::string(kFolder) + "/")) {
        entry.data[PictureCache::kHeaderBytes + (30 * rowBytes)] ^= 0x10U;
      }
    }
    ASSERT_EQ(made.cache.Resume(key, mark, 3), PictureCacheStatus::kOk);
    Bytes rest((key.height - 10) * rowBytes);
    EXPECT_EQ(made.cache.ReadRows(rest), PictureCacheStatus::kDamaged);
    EXPECT_EQ(storage.OpenCount(), 0);
  }
  {
    // A mark that cannot be: a place past the picture's places, or every row
    // read already.
    FakeStorage storage;
    ASSERT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
    Gathering made(storage);
    Keep(made.cache, key, rows);
    const PictureCache::Mark mark = markAfter(made.cache, 10);
    PictureCache::Mark far = mark;
    far.place = PictureCache::kPlaces;
    EXPECT_EQ(made.cache.Resume(key, far, 0), PictureCacheStatus::kMisused);
    PictureCache::Mark done = mark;
    done.rows = key.height;
    EXPECT_EQ(made.cache.Resume(key, done, 0), PictureCacheStatus::kMisused);
    EXPECT_EQ(storage.OpenCount(), 0);
  }
}

// Changes one byte of the rows of every picture in the cache.
void DamageRows(FakeStorage& storage) {
  for (auto& [path, entry] : storage.entries) {
    if (path.starts_with(std::string(kFolder) + "/")) {
      ASSERT_GT(entry.data.size(), PictureCache::kHeaderBytes + 3);
      entry.data[PictureCache::kHeaderBytes + 3] ^= 0x10U;
    }
  }
}

// Reads the picture of `key` from where `mark` stands. Returns the last
// status, and leaves in `rows` the rows that the cache returned with kOk.
PictureCacheStatus ReadFrom(PictureCache& cache, const PictureKey& key, const PictureCache::Mark& mark, Bytes& rows) {
  rows.clear();
  PictureCacheStatus status = cache.Resume(key, mark, 0);
  while (status == PictureCacheStatus::kOk && cache.Rows() < key.height) {
    Bytes row(PictureCache::RowBytesFor(key));
    status = cache.ReadRows(row);
    if (status == PictureCacheStatus::kOk) {
      rows.insert(rows.end(), row.begin(), row.end());
    }
  }
  return status;
}

TEST(PictureCache, FindsAPictureNoMoreOnceItHasFoundItsRowsDamaged) {
  FakeStorage storage;
  ASSERT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
  Gathering made(storage);
  PictureCache& cache = made.cache;
  const Bytes rows = RowsFor(Key());
  Keep(cache, Key(), rows);
  ASSERT_NO_FATAL_FAILURE(DamageRows(storage));
  ASSERT_EQ(cache.BeginRead(Key()), PictureCacheStatus::kOk);
  const std::optional<PictureCache::Mark> mark = cache.Where();
  if (!mark) {
    FAIL() << "a read under way said nothing of where it stood";
  }
  Bytes read(rows.size());
  storage.written.clear();
  EXPECT_EQ(cache.ReadRows(read), PictureCacheStatus::kDamaged);
  EXPECT_EQ(storage.OpenCount(), 0);
  // That took one write, of the header's sector.
  ASSERT_EQ(storage.written.size(), 1U);
  EXPECT_EQ(storage.written[0].offset, 0U);
  EXPECT_EQ(storage.written[0].size, PictureCache::kHeaderBytes);
  EXPECT_EQ(cache.BeginRead(Key()), PictureCacheStatus::kDamaged);
  Gathering again(storage);  // As after a restart.
  EXPECT_EQ(again.cache.BeginRead(Key()), PictureCacheStatus::kDamaged);

  // A caller with a mark for it reads the same rows as before, and the cache
  // writes nothing more.
  Bytes same;
  storage.written.clear();
  EXPECT_EQ(ReadFrom(cache, Key(), *mark, same), PictureCacheStatus::kDamaged);
  EXPECT_EQ(same, Bytes(read.begin(), read.end() - static_cast<std::ptrdiff_t>(PictureCache::RowBytesFor(Key()))));
  EXPECT_TRUE(storage.written.empty());

  // Stored again, it goes into its own file and is found there.
  Keep(cache, Key(), rows);
  Bytes back;
  EXPECT_EQ(ReadBack(cache, Key(), back), PictureCacheStatus::kOk);
  EXPECT_EQ(back, rows);
  std::size_t files = 0;
  for (const auto& [path, entry] : storage.entries) {
    files += path.starts_with(std::string(kFolder) + "/") ? 1 : 0;
  }
  EXPECT_EQ(files, 1U);
}

TEST(PictureCache, FindsTheDamageAgainWhereStorageFailsToUnlistThePicture) {
  FakeStorage storage;
  ASSERT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
  Gathering made(storage);
  Keep(made.cache, Key(), RowsFor(Key()));
  ASSERT_NO_FATAL_FAILURE(DamageRows(storage));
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
  const std::vector<PictureKey> keys = KeysOfOneHome(Key(), 3);
  ASSERT_EQ(keys.size(), 3U);
  // The mark that Stored() returns reads a picture from its first row, listed
  // or not.
  std::vector<PictureCache::Mark> marks;
  for (std::size_t at = 0; at < 2; ++at) {
    const bool listed = at == 0;
    const Bytes rows = RowsFor(keys[at], static_cast<std::uint8_t>(at));
    ASSERT_EQ(cache.BeginWrite(keys[at]), PictureCacheStatus::kOk);
    ASSERT_EQ(cache.WriteRows(rows), PictureCacheStatus::kOk);
    ASSERT_EQ(cache.FinishWrite(listed), PictureCacheStatus::kOk);
    marks.push_back(cache.Stored());
    EXPECT_EQ(marks[at].rows, 0U);
    storage.reads.clear();
    Bytes read;
    EXPECT_EQ(ReadFrom(cache, keys[at], marks[at], read), PictureCacheStatus::kOk) << at;
    EXPECT_EQ(read, rows) << at;
    EXPECT_EQ(std::count_if(storage.reads.begin(), storage.reads.end(),
                            [](const FakeStorage::ReadCall& call) { return call.offset == 0; }),
              1)
        << at;
    EXPECT_EQ(cache.BeginRead(keys[at]), listed ? PictureCacheStatus::kOk : PictureCacheStatus::kDamaged);
    cache.Close();
  }
  // While its caller keeps it, no other picture takes its file. Once the
  // caller does not, the next picture does, before any place without a file.
  const PictureKey* kept = &keys[1];
  ASSERT_EQ(cache.BeginWrite(keys[2], {&kept, 1}), PictureCacheStatus::kOk);
  ASSERT_EQ(cache.WriteRows(RowsFor(keys[2])), PictureCacheStatus::kOk);
  ASSERT_EQ(cache.FinishWrite(), PictureCacheStatus::kOk);
  EXPECT_NE(cache.Stored().place, marks[1].place);
  Bytes read;
  EXPECT_EQ(ReadFrom(cache, keys[1], marks[1], read), PictureCacheStatus::kOk);
  EXPECT_EQ(read, RowsFor(keys[1], 1));
  PictureKey other = keys[2];
  while (other == keys[2] || other == keys[0] || other == keys[1] || FileFor(other) != FileFor(keys[0])) {
    ++other.sourceSize;
  }
  Keep(cache, other, RowsFor(other));
  EXPECT_EQ(cache.Stored().place, marks[1].place);
  EXPECT_EQ(ReadFrom(cache, keys[1], marks[1], read), PictureCacheStatus::kOther);
  EXPECT_TRUE(There(cache, keys[0]));
  EXPECT_TRUE(There(cache, keys[2]));
}

TEST(PictureCache, StoresAPictureBesideAnUnlistedCopyOfItThatTheCallerKeeps) {
  // The same picture twice on a page: the caller still reads the first copy,
  // which is unlisted, when it stores the second.
  FakeStorage storage;
  ASSERT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
  Gathering made(storage);
  PictureCache& cache = made.cache;
  const PictureKey key = Key();
  const PictureKey* kept = &key;
  ASSERT_EQ(cache.BeginWrite(key), PictureCacheStatus::kOk);
  ASSERT_EQ(cache.WriteRows(RowsFor(key, 1)), PictureCacheStatus::kOk);
  ASSERT_EQ(cache.FinishWrite(/*listed=*/false), PictureCacheStatus::kOk);
  const PictureCache::Mark first = cache.Stored();
  ASSERT_EQ(cache.BeginWrite(key, {&kept, 1}), PictureCacheStatus::kOk);
  ASSERT_EQ(cache.WriteRows(RowsFor(key, 2)), PictureCacheStatus::kOk);
  ASSERT_EQ(cache.FinishWrite(), PictureCacheStatus::kOk);
  Bytes read;
  EXPECT_EQ(ReadFrom(cache, key, first, read), PictureCacheStatus::kOk);
  EXPECT_EQ(read, RowsFor(key, 1));
  // A search passes over the unlisted copy.
  EXPECT_EQ(ReadBack(cache, key, read), PictureCacheStatus::kOk);
  EXPECT_EQ(read, RowsFor(key, 2));
}

TEST(PictureCache, RejectsEveryCallUntilItHasASectorToGatherIn) {
  FakeStorage storage;
  ASSERT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
  PictureCache cache(storage, kFolder);
  EXPECT_EQ(cache.BeginWrite(Key()), PictureCacheStatus::kMisused);
  EXPECT_EQ(cache.BeginRead(Key()), PictureCacheStatus::kMisused);
  Bytes small(PictureCache::kSectorBytes - 1);
  cache.GatherIn(small);
  EXPECT_EQ(cache.BeginWrite(Key()), PictureCacheStatus::kMisused);
  EXPECT_EQ(cache.BeginRead(Key()), PictureCacheStatus::kMisused);
  EXPECT_FALSE(storage.Has(std::string(kFolder)));
  Bytes enough(PictureCache::kSectorBytes);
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
      // The first two sectors' worth is written; the rest fails at the end.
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
    Bytes read;
    EXPECT_EQ(ReadBack(cache, key, read), PictureCacheStatus::kDamaged);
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
