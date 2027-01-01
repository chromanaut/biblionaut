// The fuzz target for the picture cache (draw/picture_cache.h), which reads a
// file on the card.
//
// The file has a fixed number of lists. Each list links its pictures from the
// newest to the oldest, and a search reads only the list of its picture.
//
// The input:
//
//   byte 0    bit 0: the target corrects the checksums of the file's header and
//             of each picture's header. It looks up a picture that one of those
//             headers describes, so that the cache reads the picture's rows.
//             Otherwise the target looks up one fixed picture
//             bit 1: with bit 0, the target also corrects the checksums of the
//             rows
//             bits 2 to 4: how many rows the target reads in each call, minus
//             one. With bit 0, these bits modulo 3 also select the picture to
//             look up: the newest of its list, or the picture one or two places
//             before it
//             bits 5 and 6: the memory in which the cache gathers rows: one
//             sector, two and part of a third, three, or eight and a few bytes
//             bit 7: between two calls that read rows, the target leaves the
//             read, looks for another picture, and resumes the read
//             (PictureCache::Resume())
//   byte 1    bit 0: the rest of the input is the whole file. Otherwise the
//             rest is the pictures, and the target adds the file's header and
//             its lists before them. Only one of these lists is not empty
//             bits 1 to 7: where the newest picture of that list begins, in
//             units of 128 bytes from the first picture's place
//   the rest  the file, or its pictures
//
// The target has its own search of the format, Find(). It checks that:
//
//   - every read ends in a status, and a call returns rows only with kOk;
//   - a search finds a picture only if Find() does, at the same place, and
//     reads no more than the headers that it may examine;
//   - the same is true of a search for the picture that fits a box, both for a
//     box of the picture's own size and for a box that is longer in one
//     direction. The search returns the size of the picture that it finds, and
//     changes nothing if it finds none;
//   - if the last call returned kOk, the rows are the file's own rows, and
//     their checksum is the header's;
//   - after the cache has read every row of a picture and the rows' checksum is
//     wrong, no search finds that copy. A mark that the cache returned earlier
//     still reads the same rows;
//   - Where() returns a mark during a read, and nothing after the read ends. In
//     an unchanged file, Resume() continues from the row of the mark;
//   - whatever the file holds, the cache can store another picture in it, or in
//     a file that it starts over, and read it back unchanged
//     (CheckStoringAnother()). The cache writes and reads that picture in whole
//     sectors. A search for a box that the picture fits finds it too.
//     Afterward, the cache still finds the first picture, with the same rows;
//   - no search finds a picture that the caller did not finish writing, or a
//     picture that it stored unlisted. The mark that Stored() returns still
//     reads an unlisted picture back unchanged;
//   - the cache stores a picture again in the same place;
//   - a cache without memory to gather rows refuses to store or read;
//   - the cache has at most one file open, and none after Close().

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "core/checksum.h"
#include "core/text.h"
#include "draw/picture_cache.h"
#include "fuzz_support.h"
#include "storage_fakes.h"

namespace {

using bn::draw::PictureCache;
using bn::draw::PictureCacheStatus;
using bn::draw::PictureKey;
using bn::draw::PictureSize;
using Bytes = std::vector<std::uint8_t>;

constexpr std::string_view kPath = "/.p/book";
constexpr std::uint32_t kLists = 128;
constexpr std::uint64_t kOwner = 0x0123456789ABCDEF;
constexpr std::size_t kSector = PictureCache::kSectorBytes;
constexpr std::size_t kFirst = 2 * kSector;  // The offset of the first picture.
constexpr std::size_t kFileChecked = 24;
constexpr std::size_t kHeaderChecked = 48;

std::uint32_t Get16(const Bytes& from, std::size_t at) {
  return std::uint32_t{from[at]} | (std::uint32_t{from[at + 1]} << 8U);
}

std::uint32_t Get32(const Bytes& from, std::size_t at) { return Get16(from, at) | (Get16(from, at + 2) << 16U); }

std::uint64_t Get64(const Bytes& from, std::size_t at) {
  return std::uint64_t{Get32(from, at)} | (std::uint64_t{Get32(from, at + 4)} << 32U);
}

void Put32(Bytes& to, std::size_t at, std::uint32_t value) {
  for (std::size_t byte = 0; byte < 4; ++byte) {
    to[at + byte] = static_cast<std::uint8_t>(value >> (8U * byte));
  }
}

bool Begins(const Bytes& file, std::size_t at, std::string_view magic) {
  return at + kSector <= file.size() &&
         std::equal(magic.begin(), magic.end(), file.begin() + static_cast<std::ptrdiff_t>(at));
}

std::uint32_t Sum(const Bytes& file, std::size_t from, std::size_t count) {
  return bn::core::Crc32(std::span(file).subspan(from, count));
}

// Returns the key of the picture that the header at `at` describes.
PictureKey KeyAt(const Bytes& file, std::size_t at) {
  return {.source = Get64(file, at + 16),
          .sourceSize = Get32(file, at + 24),
          .sourceModified = Get32(file, at + 28),
          .width = static_cast<std::uint16_t>(Get16(file, at + 8)),
          .height = static_cast<std::uint16_t>(Get16(file, at + 10)),
          .levels = static_cast<std::uint16_t>(Get16(file, at + 6)),
          .turn = file[at + 12],
          .list = static_cast<std::uint16_t>(Get16(file, at + 14))};
}

std::size_t RowsOf(const PictureKey& key) { return PictureCache::RowBytesFor(key) * key.height; }

std::size_t WholeSectors(std::size_t bytes) { return ((bytes + kSector - 1) / kSector) * kSector; }

// Returns where the file holds the entry of the list of `key`.
std::size_t EntryOf(const PictureKey& key) { return kSector + (std::size_t{4} * (key.list % kLists)); }

// Returns whether `width` by `height` is the largest size that fits in `box`
// with the proportions of an original of `ofWidth` by `ofHeight`.
bool Fits(std::uint64_t width, std::uint64_t height, std::uint64_t ofWidth, std::uint64_t ofHeight,
          const PictureKey& box) {
  if (ofWidth == 0 || ofHeight == 0) {
    return false;
  }
  // Returns whether `side` is `of` scaled by `to` over `from`, rounded down,
  // but at least 1.
  const auto scaled = [](std::uint64_t side, std::uint64_t of, std::uint64_t to, std::uint64_t from) {
    return side == 1 ? of * to < 2 * from : side != 0 && side * from <= of * to && of * to < (side + 1) * from;
  };
  // The picture is as wide as the box, unless it would then be at least a row
  // higher than the box.
  return ofHeight * box.width < (std::uint64_t{box.height} + 1) * ofWidth
             ? width == box.width && scaled(height, ofHeight, box.width, ofWidth)
             : height == box.height && scaled(width, ofWidth, box.height, ofHeight);
}

// Returns whether the picture at `at` is the picture of `key`, or, if `fitted`,
// the picture that fits in a box of the size in `key`.
bool IsWanted(const Bytes& file, std::size_t at, const PictureKey& key, bool fitted) {
  PictureKey held = KeyAt(file, at);
  if (fitted) {
    if (!Fits(held.width, held.height, Get32(file, at + 40), Get32(file, at + 44), key)) {
      return false;
    }
    held.width = key.width;
    held.height = key.height;
  }
  return held == key;
}

// Searches `file` for the picture of `key` by the format in
// docs/picture-cache.md (The file), and returns where it begins.
std::optional<std::size_t> Find(const Bytes& file, const PictureKey& key, bool fitted = false) {
  const std::size_t size = file.size() - (file.size() % kSector);
  if (size < kFirst || !Begins(file, 0, "BNPF") || Get16(file, 4) != 1 || Get32(file, 8) != kLists ||
      Get64(file, 16) != kOwner || Get32(file, kFileChecked) != Sum(file, 0, kFileChecked)) {
    return std::nullopt;
  }
  std::size_t at = Get32(file, EntryOf(key));
  std::size_t end = size;  // The offset of the next newer picture in the list.
  for (std::size_t look = 0; look < PictureCache::kLooks && at != 0; ++look) {
    if (at % kSector != 0 || at < kFirst || at >= end || !Begins(file, at, "BNPC") || Get16(file, at + 4) != 1 ||
        Get32(file, at + kHeaderChecked) != Sum(file, at, kHeaderChecked)) {
      return std::nullopt;
    }
    const PictureKey held = KeyAt(file, at);
    if (at + kSector + WholeSectors(RowsOf(held)) > end) {
      return std::nullopt;
    }
    if (IsWanted(file, at, key, fitted) && file[at + 13] == 0) {
      return at;
    }
    end = at;
    at = Get32(file, at + 36);
  }
  return std::nullopt;
}

// Corrects the checksums of the file's header and of each picture's header, and
// the checksums of the rows if `rows`.
void Mend(Bytes& file, bool rows) {
  if (Begins(file, 0, "BNPF")) {
    Put32(file, 8, kLists);
    Put32(file, 16, static_cast<std::uint32_t>(kOwner));
    Put32(file, 20, static_cast<std::uint32_t>(kOwner >> 32U));
    Put32(file, kFileChecked, Sum(file, 0, kFileChecked));
  }
  for (std::size_t at = kFirst; at + kSector <= file.size(); at += kSector) {
    if (!Begins(file, at, "BNPC")) {
      continue;
    }
    if (rows) {
      const std::size_t from = at + kSector;
      Put32(file, at + 32, Sum(file, from, std::min(file.size() - from, RowsOf(KeyAt(file, at)))));
    }
    Put32(file, at + kHeaderChecked, Sum(file, at, kHeaderChecked));
  }
}

// Returns the file that the rest of the input describes.
Bytes FileFrom(unsigned form, std::span<const std::uint8_t> rest) {
  if ((form & 1U) != 0) {
    return {rest.begin(), rest.end()};
  }
  Bytes file(kFirst);
  file[0] = 'B';
  file[1] = 'N';
  file[2] = 'P';
  file[3] = 'F';
  file[4] = 1;
  Put32(file, 8, kLists);
  Put32(file, 16, static_cast<std::uint32_t>(kOwner));
  Put32(file, 20, static_cast<std::uint32_t>(kOwner >> 32U));
  Put32(file, kFileChecked, Sum(file, 0, kFileChecked));
  file.insert(file.end(), rest.begin(), rest.end());
  const std::size_t newest = kFirst + (std::size_t{128} * (form >> 1U));
  const PictureKey key = newest + kSector <= file.size() ? KeyAt(file, newest) : PictureKey{};
  Put32(file, EntryOf(key), static_cast<std::uint32_t>(newest));
  return file;
}

// Returns the key of a picture that a header in the file describes: the picture
// `back` places before the newest of the first list that is not empty.
std::optional<PictureKey> Described(const Bytes& file, std::size_t back) {
  if (file.size() < kFirst) {
    return std::nullopt;
  }
  std::size_t at = 0;
  for (std::size_t list = 0; list < kLists && at == 0; ++list) {
    at = Get32(file, kSector + (4 * list));
  }
  std::optional<PictureKey> key;
  for (std::size_t step = 0; step <= back && at >= kFirst && Begins(file, at, "BNPC"); ++step) {
    key = KeyAt(file, at);
    at = Get32(file, at + 36);
  }
  return key;
}

// Interrupts the read of the picture of `key` with a search for another
// picture, and resumes the read. Closes the file in between if the mark's row
// is even. The read must resume, because the file has not changed. The mark's
// row also selects how many rows the cache is told to expect: as many as the
// memory holds, one, or `rowsAtATime`, which the target reads next.
PictureCacheStatus LeaveAndResume(PictureCache& cache, const PictureKey& key, std::size_t rowsAtATime) {
  const std::optional<PictureCache::Mark> mark = cache.Where();
  BN_FUZZ_CHECK(mark.has_value() && mark->rows == cache.Rows(), "a read under way did not say where it stood");
  if (!mark) {
    return PictureCacheStatus::kMisused;
  }
  PictureKey other = key;
  other.source ^= 1U;
  static_cast<void>(cache.BeginRead(other));
  if (mark->rows % 2 == 0) {
    cache.Close();
  }
  const std::uint32_t expected[] = {0, 1, static_cast<std::uint32_t>(rowsAtATime)};
  const PictureCacheStatus resumed = cache.Resume(key, *mark, expected[mark->rows % 3]);
  BN_FUZZ_CHECK(resumed == PictureCacheStatus::kOk, "a read did not resume in a file that had not changed");
  BN_FUZZ_CHECK(cache.Rows() == mark->rows, "a resumed read did not continue where it stood");
  return resumed;
}

// Continues a read whose last call returned `status`, and reads `rowsAtATime`
// rows in each call. Stores in `rows` the rows that the cache returned with
// kOk. Returns the last status.
PictureCacheStatus ReadOn(PictureCache& cache, const PictureKey& key, PictureCacheStatus status,
                          std::size_t rowsAtATime, bool resuming, Bytes& rows) {
  rows.clear();
  while (status == PictureCacheStatus::kOk && cache.Rows() < key.height) {
    if (resuming && cache.Rows() > 0) {
      status = LeaveAndResume(cache, key, rowsAtATime);
      if (status != PictureCacheStatus::kOk) {
        break;
      }
    }
    const std::size_t count = std::min<std::size_t>(rowsAtATime, key.height - cache.Rows());
    Bytes piece(count * PictureCache::RowBytesFor(key));
    const std::uint32_t before = cache.Rows();
    status = cache.ReadRows(piece);
    BN_FUZZ_CHECK(status != PictureCacheStatus::kOk || cache.Rows() == before + count,
                  "a call that said ok did not give the rows asked for");
    BN_FUZZ_CHECK(cache.Rows() <= key.height, "more rows were given than the picture has");
    if (status == PictureCacheStatus::kOk) {
      rows.insert(rows.end(), piece.begin(), piece.end());
    }
  }
  BN_FUZZ_CHECK(!cache.Where().has_value(), "a read that had ended said where it stood");
  return status;
}

// Returns whether the cache can store a picture with that key. A picture may
// not exceed the longest file.
bool Possible(const PictureKey& key) {
  return key.width != 0 && key.height != 0 && PictureCache::BitsFor(key.levels) != 0 &&
         kFirst + kSector + WholeSectors(RowsOf(key)) <= PictureCache::kMostFileBytes;
}

// Call this after the cache has read every row of the picture of `key` and
// found them damaged. `rows` are the rows that the cache returned before the
// last call. A mark for the first row must read the same rows again. The list
// can have more copies of the picture. Each search finds the next copy, until
// the cache has read all of them.
void CheckDamagedRows(PictureCache& cache, const PictureKey& key, const PictureCache::Mark& first, const Bytes& rows,
                      std::size_t rowsAtATime) {
  Bytes again;
  BN_FUZZ_CHECK(
      ReadOn(cache, key, cache.Resume(key, first, 0), rowsAtATime, false, again) == PictureCacheStatus::kDamaged &&
          again == rows,
      "a mark did not read damaged rows the same again");
  std::size_t found = 1;
  for (; found <= PictureCache::kLooks && cache.BeginRead(key) == PictureCacheStatus::kOk; ++found) {
    const std::optional<PictureCache::Mark> mark = cache.Where();
    BN_FUZZ_CHECK(mark && mark->at != first.at, "a search found a picture whose rows the cache had found damaged");
    if (ReadOn(cache, key, PictureCacheStatus::kOk, rowsAtATime, false, again) == PictureCacheStatus::kOk) {
      return;  // Another copy, with undamaged rows.
    }
  }
  BN_FUZZ_CHECK(found <= PictureCache::kLooks, "searches found more copies of a picture than they look at");
}

// Checks the search for the picture that fits in the box of `box`. The search
// must find what Find() finds in `file`, the bytes of the card's file.
void CheckFitted(bn::test::FakeStorage& storage, PictureCache& cache, const PictureKey& box, const Bytes& file) {
  PictureKey key = box;
  storage.reads.clear();
  const PictureCacheStatus status = cache.BeginReadFitted(key);
  BN_FUZZ_CHECK(storage.reads.size() <= 2 + PictureCache::kLooks, "a search for a box read more than it may");
  const std::optional<PictureCache::Mark> mark = cache.Where();
  BN_FUZZ_CHECK((status == PictureCacheStatus::kOk) == mark.has_value(), "a search for a box did not begin a read");
  const std::optional<std::size_t> there = Possible(box) ? Find(file, box, true) : std::nullopt;
  BN_FUZZ_CHECK(mark.has_value() == there.has_value() && (!mark || mark->at == *there),
                "a search for a box and a second reading of the file did not find the same");
  BN_FUZZ_CHECK(key == (there ? KeyAt(file, *there) : box), "a search for a box returned another size");
  cache.End();
}

// Stores `rows` as the picture of `key`, `rowsAtATime` rows in each call.
bool Store(PictureCache& cache, const PictureKey& key, const Bytes& rows, std::size_t rowsAtATime, bool listed,
           PictureSize original = {}) {
  if (cache.BeginWrite(key, {}, original) != PictureCacheStatus::kOk) {
    return false;
  }
  const std::size_t each = rowsAtATime * PictureCache::RowBytesFor(key);
  for (std::size_t at = 0; at < rows.size(); at += each) {
    if (cache.WriteRows(std::span(rows).subspan(at, std::min(each, rows.size() - at))) != PictureCacheStatus::kOk) {
      return false;
    }
  }
  return cache.FinishWrite(listed) == PictureCacheStatus::kOk;
}

// Checks that the cache can store another picture in the file, whatever the
// file holds, and read the picture back. If the file's length is even, the
// picture is as wide as a page. Otherwise its rows are 13 bytes long, so they
// end at every offset within a sector. The file's length also determines the
// number of rows, which often exceeds what the memory holds. The picture and
// `key` are in different lists.
void CheckStoringAnother(bn::test::FakeStorage& storage, PictureCache& cache, const PictureKey& key, const Bytes& file,
                         std::size_t rowsAtATime, bool resuming) {
  PictureKey another = key;
  another.source = bn::core::TextHash("/drawings/another.svg");
  another.list = static_cast<std::uint16_t>((key.list + 1U) % kLists);
  for (std::size_t at = 0; at + kSector <= file.size(); at += kSector) {
    if (Get64(file, at + 16) == another.source) {
      ++another.source;  // The file already has a picture with that source.
      at = 0;
    }
  }
  if (file.size() % 2 == 0) {
    another.width = 480;
    another.height = static_cast<std::uint16_t>(3 + (file.size() % 61));
    another.levels = 4;
  } else {
    another.width = 100;
    another.height = static_cast<std::uint16_t>(60 + ((file.size() % 61) * 9));
    another.levels = 2;
  }
  Bytes kept(RowsOf(another));
  for (std::size_t at = 0; at < kept.size(); ++at) {
    kept[at] = static_cast<std::uint8_t>((at * 29) + (at >> 8U));
  }

  // The caller abandons the picture before its last row, so no search may find
  // it.
  const std::size_t anotherRow = PictureCache::RowBytesFor(another);
  BN_FUZZ_CHECK(cache.BeginWrite(another) == PictureCacheStatus::kOk &&
                    cache.WriteRows(std::span(kept).first(kept.size() - anotherRow)) == PictureCacheStatus::kOk,
                "a picture could not be begun in the file there");
  BN_FUZZ_CHECK(cache.BeginRead(another) != PictureCacheStatus::kOk, "a picture given up part way was found whole");

  // The original has the same proportions, so the picture fills the width of a
  // box that is as wide as the picture.
  const PictureSize original{.width = std::uint32_t{another.width} * 3, .height = std::uint32_t{another.height} * 3};
  storage.written.clear();
  storage.reads.clear();
  BN_FUZZ_CHECK(Store(cache, another, kept, rowsAtATime, true, original),
                "a picture could not be kept in the file there");
  const PictureCache::Mark stored = cache.Stored();
  Bytes back;
  BN_FUZZ_CHECK(
      ReadOn(cache, another, cache.BeginRead(another), rowsAtATime, resuming, back) == PictureCacheStatus::kOk &&
          back == kept,
      "a picture kept in the file there was not read back the same");
  for (const auto& calls : {storage.written, storage.reads}) {
    for (const auto& call : calls) {
      BN_FUZZ_CHECK(call.offset % kSector == 0 && call.size % kSector == 0, "a call was not of whole sectors");
    }
  }
  const Bytes& now = storage.Contents(std::string(kPath));
  BN_FUZZ_CHECK(now.size() % kSector == 0, "the file does not end where a sector does");
  BN_FUZZ_CHECK(Find(now, another) == std::optional<std::size_t>{stored.at}, "the picture kept is not in the file");
  PictureKey box = another;
  box.height = static_cast<std::uint16_t>(box.height + (file.size() % 1000));
  BN_FUZZ_CHECK(Find(now, box, true) == std::optional<std::size_t>{stored.at}, "the picture kept does not fit its box");
  CheckFitted(storage, cache, box, now);

  // Stored again unlisted, the picture takes the same place, and only a caller
  // with its mark can read it.
  BN_FUZZ_CHECK(Store(cache, another, kept, rowsAtATime, false) && cache.Stored().at == stored.at,
                "a picture could not be kept unlisted in its place");
  const PictureCache::Mark unlisted = cache.Stored();
  BN_FUZZ_CHECK(cache.BeginRead(another) != PictureCacheStatus::kOk, "a search found an unlisted picture");
  back.assign(kept.size(), 0);
  BN_FUZZ_CHECK(cache.Resume(another, unlisted, 0) == PictureCacheStatus::kOk &&
                    cache.ReadRows(back) == PictureCacheStatus::kOk && back == kept,
                "an unlisted picture was not read back the same");
}

}  // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  bn::fuzz::Input input(data, size);
  const unsigned choices = input.Byte();
  const unsigned form = input.Byte();
  Bytes file = FileFrom(form, input.Rest());
  const std::size_t more = (choices >> 2U) & 7U;
  const std::size_t rowsAtATime = 1 + more;
  const bool resuming = (choices & 128U) != 0;

  PictureKey key = {.source = bn::core::TextHash("/drawings/a.svg"),
                    .sourceSize = 100,
                    .sourceModified = 1,
                    .width = 20,
                    .height = 10,
                    .levels = 2,
                    .turn = 0,
                    .list = 5};
  if ((choices & 1U) != 0) {
    Mend(file, (choices & 2U) != 0);
    key = Described(file, more % 3).value_or(key);
  }
  constexpr std::array<std::size_t, 4> kMemory = {512, 1124, 1536, 4103};
  Bytes memory(kMemory[(choices >> 5U) & 3U]);

  bn::test::FakeStorage storage;
  BN_FUZZ_CHECK(storage.Start() == bn::core::StorageStatus::kOk, "the storage did not start");
  storage.Put(std::string(kPath), file);
  PictureCache cache(storage);
  cache.Use(kPath, kLists, kOwner);
  BN_FUZZ_CHECK(
      cache.BeginWrite(key) == PictureCacheStatus::kMisused && cache.BeginRead(key) == PictureCacheStatus::kMisused,
      "a cache with no memory to gather in did not refuse");
  cache.GatherIn(memory);

  CheckFitted(storage, cache, key, file);
  PictureKey longer = key;
  std::uint16_t& side = more % 2 == 0 ? longer.height : longer.width;
  side = static_cast<std::uint16_t>(std::min<std::size_t>(65535, std::size_t{side} + 1 + (file.size() % 1000)));
  CheckFitted(storage, cache, longer, file);
  cache.Close();
  storage.reads.clear();

  PictureCacheStatus status = cache.BeginRead(key);
  const std::optional<PictureCache::Mark> first = cache.Where();
  BN_FUZZ_CHECK(storage.reads.size() <= 2 + PictureCache::kLooks, "a search read more than it may");
  const bool possible = Possible(key);
  const std::optional<std::size_t> there = possible ? Find(file, key) : std::nullopt;
  BN_FUZZ_CHECK(first.has_value() == there.has_value() && (!first || first->at == *there),
                "a search and a second reading of the file did not find the same");
  Bytes rows;
  status = ReadOn(cache, key, status, rowsAtATime, resuming, rows);
  BN_FUZZ_CHECK(status != PictureCacheStatus::kStoreFailed && (status == PictureCacheStatus::kMisused) == !possible,
                "reading ended with a status it should not have");
  const bool whole = status == PictureCacheStatus::kOk;
  if (first) {
    const std::size_t from = first->at + kSector;
    BN_FUZZ_CHECK(rows.size() <= RowsOf(key) &&
                      std::equal(rows.begin(), rows.end(), file.begin() + static_cast<std::ptrdiff_t>(from)),
                  "the rows given are not the file's");
    BN_FUZZ_CHECK(whole == (Get32(file, first->at + 32) == Sum(file, from, RowsOf(key))),
                  "rows were given whose checksum is not the header's, or not given though it is");
    if (!whole) {
      CheckDamagedRows(cache, key, *first, rows, rowsAtATime);
    }
  }

  CheckStoringAnother(storage, cache, key, file, rowsAtATime, resuming);
  if (whole) {
    // The cache still has the picture that the target looked up, and stores it
    // again in the same place.
    Bytes back;
    BN_FUZZ_CHECK(
        ReadOn(cache, key, cache.BeginRead(key), rowsAtATime, false, back) == PictureCacheStatus::kOk && back == rows,
        "a picture was lost when another was kept");
    const std::size_t before = storage.Contents(std::string(kPath)).size();
    BN_FUZZ_CHECK(Store(cache, key, rows, rowsAtATime, true) && storage.Contents(std::string(kPath)).size() == before &&
                      ReadOn(cache, key, cache.BeginRead(key), rowsAtATime, false, back) == PictureCacheStatus::kOk &&
                      back == rows,
                  "a picture could not be kept again in its place");
  }
  BN_FUZZ_CHECK(storage.OpenCount() <= 1, "more than one file was left open");
  cache.Close();
  BN_FUZZ_CHECK(storage.OpenCount() == 0, "a file was left open");
  return 0;
}
