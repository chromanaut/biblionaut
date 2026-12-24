// The fuzz target for the picture cache (draw/picture_cache.h), reading a
// file on the card.
//
// The input:
//
//   byte 0   bit 0: the target corrects the header's own checksum, and
//                   looks up the picture that the header describes, so
//                   that the cache reads the rows; otherwise the target
//                   looks up one fixed picture, whatever the header states
//            bit 1: the target corrects the rows' checksum as well
//            bits 2 to 4: how many rows the target reads in each call,
//                   minus one
//            bits 5 and 6: how much memory the cache gathers rows in: one
//                   sector, two and part of a third, three, or eight and a
//                   few bytes
//            bit 7: after each call that reads rows, the target leaves the
//                   read, looks for another picture, and resumes the read
//                   where it stood (PictureCache::Resume())
//   the rest the file, which the target puts wherever the cache could look
//            for a picture
//
// What must hold, whatever the bytes are:
//
//   - reading ends in a status, and a call returns rows only when it
//     returns ok;
//   - the cache can store another picture among those files, and read it
//     back unchanged: a picture with more rows than the memory holds, as
//     many as the file's length determines, written and read the same few
//     rows in each call. It is a page wide, or, for a file of odd length,
//     has rows of 13 bytes, which end at every offset within a sector;
//   - a cache with no memory to gather in stores and reads nothing;
//   - as the cache stores that picture and reads it back, it writes and
//     reads storage from the start of a sector, in whole sectors except for
//     the last write of the rows; the part of the header's sector that the
//     header does not use is zero; and the cache does not find a picture
//     complete if its writing was abandoned partway through;
//   - the cache returns no more rows than the picture has, and leaves no
//     file open once reading has ended;
//   - once every row of a picture has been read and the rows' checksum is
//     wrong, no search finds a file that the cache has read so, and the
//     rows read the same from a mark taken before;
//   - a picture stored unlisted is found by no search, and its caller reads it
//     back unchanged from the mark that the cache returned;
//   - a read under way says where it stands, and one that has ended does
//     not; a read resumes in a file that has not changed since, and
//     continues from the row where it stood;
//   - when the cache returned every row and the last call returned ok, the
//     rows are the file's own rows, the header describes the picture looked
//     up, and the rows' checksum is the header's;
//   - those rows, stored again as that picture, read back unchanged.

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "core/checksum.h"
#include "draw/picture_cache.h"
#include "fuzz_support.h"
#include "storage_fakes.h"

namespace {

using bn::draw::PictureCache;
using bn::draw::PictureCacheStatus;
using bn::draw::PictureKey;
using Bytes = std::vector<std::uint8_t>;

constexpr std::string_view kFolder = "/.p";
constexpr std::size_t kHeaderChecked = 40;

std::uint32_t Get16(const Bytes& from, std::size_t at) {
  return std::uint32_t{from[at]} | (std::uint32_t{from[at + 1]} << 8U);
}

std::uint32_t Get32(const Bytes& from, std::size_t at) { return Get16(from, at) | (Get16(from, at + 2) << 16U); }

void Put32(Bytes& to, std::size_t at, std::uint32_t value) {
  for (std::size_t byte = 0; byte < 4; ++byte) {
    to[at + byte] = static_cast<std::uint8_t>(value >> (8U * byte));
  }
}

// The key of the picture that the header in `file` describes.
PictureKey KeyIn(const Bytes& file) {
  return {.source = std::uint64_t{Get32(file, 16)} | (std::uint64_t{Get32(file, 20)} << 32U),
          .sourceSize = Get32(file, 24),
          .sourceModified = Get32(file, 28),
          .width = static_cast<std::uint16_t>(Get16(file, 8)),
          .height = static_cast<std::uint16_t>(Get16(file, 10)),
          .levels = static_cast<std::uint16_t>(Get16(file, 6)),
          .turn = file[12]};
}

// Storage with `file` in every slot.
void PutEverywhere(bn::test::FakeStorage& storage, const Bytes& file) {
  constexpr std::string_view kDigits = "0123456789abcdef";
  for (std::size_t slot = 0; slot < PictureCache::kSlots; ++slot) {
    storage.Put(std::string(kFolder) + "/" + kDigits[slot / 16] + kDigits[slot % 16], file);
  }
}

// Leaves the read of the picture of `key` under way in `cache`, looks for
// another picture, and resumes the read where it stood. The files have not
// changed, so the read resumes. The target reads `rowsAtATime` rows next, and
// tells the cache to expect as many as the memory holds, one row, or those
// rows, in turn.
PictureCacheStatus LeaveAndResume(PictureCache& cache, const PictureKey& key, std::size_t rowsAtATime) {
  const std::optional<PictureCache::Mark> mark = cache.Where();
  BN_FUZZ_CHECK(mark.has_value() && mark->rows == cache.Rows(), "a read under way did not say where it stood");
  if (!mark) {
    return PictureCacheStatus::kMisused;
  }
  cache.Close();
  PictureKey other = key;
  other.source ^= 1U;
  static_cast<void>(cache.BeginRead(other));
  cache.Close();
  const std::uint32_t expected[] = {0, 1, static_cast<std::uint32_t>(rowsAtATime)};
  const PictureCacheStatus resumed = cache.Resume(key, *mark, expected[mark->rows % 3]);
  BN_FUZZ_CHECK(resumed == PictureCacheStatus::kOk, "a read did not resume in a file that had not changed");
  BN_FUZZ_CHECK(cache.Rows() == mark->rows, "a resumed read did not continue where it stood");
  return resumed;
}

// The cache has read every row of the picture of `key` and found them damaged,
// `rows` those it returned before the last call. A caller with a mark for the
// first row reads the same rows again. Every one of the picture's places holds
// the same file, so each search finds the next of them until the cache has read
// them all.
void CheckDamagedRows(PictureCache& cache, const PictureKey& key, const PictureCache::Mark& first, const Bytes& rows,
                      std::size_t rowsAtATime) {
  const std::size_t rowBytes = PictureCache::RowBytesFor(key);
  const auto readOn = [&cache, &key, rowBytes, rowsAtATime](PictureCacheStatus began, Bytes& back) {
    PictureCacheStatus reading = began;
    while (reading == PictureCacheStatus::kOk && cache.Rows() < key.height) {
      Bytes piece(std::min<std::size_t>(rowsAtATime, key.height - cache.Rows()) * rowBytes);
      reading = cache.ReadRows(piece);
      if (reading == PictureCacheStatus::kOk) {
        back.insert(back.end(), piece.begin(), piece.end());
      }
    }
    return reading;
  };
  Bytes again;
  BN_FUZZ_CHECK(readOn(cache.Resume(key, first, 0), again) == PictureCacheStatus::kDamaged && again == rows,
                "a mark did not read damaged rows the same again");
  std::size_t found = 1;
  for (; found <= PictureCache::kPlaces && cache.BeginRead(key) == PictureCacheStatus::kOk; ++found) {
    Bytes back;
    BN_FUZZ_CHECK(readOn(PictureCacheStatus::kOk, back) == PictureCacheStatus::kDamaged,
                  "damaged rows were given as sound");
  }
  BN_FUZZ_CHECK(found == PictureCache::kPlaces, "a search found a picture whose rows the cache had found damaged");
}

}  // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  bn::fuzz::Input input(data, size);
  const unsigned choices = input.Byte();
  const std::span<const std::uint8_t> rest = input.Rest();
  Bytes file(rest.begin(), rest.end());

  PictureKey key = {.source = PictureKey::PathHash("/drawings/a.svg"),
                    .sourceSize = 100,
                    .sourceModified = 1,
                    .width = 20,
                    .height = 10,
                    .levels = 2,
                    .turn = 0};
  const bool mended = (choices & 1U) != 0 && file.size() >= PictureCache::kHeaderBytes;
  if (mended) {
    key = KeyIn(file);
    const std::size_t rowsAt = PictureCache::kHeaderBytes;
    const std::size_t rowBytes = PictureCache::RowBytesFor(key);
    if ((choices & 2U) != 0 && PictureCache::BitsFor(key.levels) != 0) {
      const std::size_t rowsEnd = std::min(file.size(), rowsAt + (rowBytes * key.height));
      Put32(file, 32, bn::core::Crc32(std::span(file).subspan(rowsAt, rowsEnd - rowsAt)));
    }
    Put32(file, kHeaderChecked, bn::core::Crc32(std::span(file).first(kHeaderChecked)));
  }
  const std::size_t rowsAtATime = 1 + ((choices >> 2U) & 7U);
  const bool resuming = (choices & 128U) != 0;
  constexpr std::array<std::size_t, 4> kMemory = {512, 1124, 1536, 4103};
  Bytes memory(kMemory[(choices >> 5U) & 3U]);

  bn::test::FakeStorage storage;
  BN_FUZZ_CHECK(storage.Start() == bn::core::StorageStatus::kOk, "the storage did not start");
  PutEverywhere(storage, file);
  PictureCache cache(storage, kFolder);
  cache.GatherIn(memory);
  PictureCacheStatus status = cache.BeginRead(key);
  const std::size_t rowBytes = PictureCache::RowBytesFor(key);
  const std::optional<PictureCache::Mark> first = cache.Where();
  Bytes rows;
  while (status == PictureCacheStatus::kOk && cache.Rows() < key.height) {
    if (resuming && cache.Rows() > 0) {
      status = LeaveAndResume(cache, key, rowsAtATime);
      if (status != PictureCacheStatus::kOk) {
        break;
      }
    }
    const std::size_t count = std::min<std::size_t>(rowsAtATime, key.height - cache.Rows());
    Bytes piece(count * rowBytes);
    const std::uint32_t before = cache.Rows();
    status = cache.ReadRows(piece);
    if (status == PictureCacheStatus::kOk) {
      BN_FUZZ_CHECK(cache.Rows() == before + count, "a call that said ok did not give the rows asked for");
      rows.insert(rows.end(), piece.begin(), piece.end());
    }
    BN_FUZZ_CHECK(cache.Rows() <= key.height, "more rows were given than the picture has");
  }
  BN_FUZZ_CHECK(status == PictureCacheStatus::kOk || status == PictureCacheStatus::kOther ||
                    status == PictureCacheStatus::kDamaged || status == PictureCacheStatus::kMisused,
                "reading ended with a status it should not have");
  BN_FUZZ_CHECK(storage.OpenCount() == 0, "a file was left open once reading had ended");
  BN_FUZZ_CHECK(!cache.Where().has_value(), "a read that had ended said where it stood");
  if (status == PictureCacheStatus::kDamaged && first && cache.Rows() == key.height) {
    CheckDamagedRows(cache, key, *first, rows, rowsAtATime);
  }

  // Whatever the files hold, the cache can store another picture among
  // them, in place of one of them, and read it back: a picture a page wide,
  // with as many rows as the file's length determines, which is more than
  // the memory holds as often as not.
  {
    const std::size_t sector = PictureCache::kSectorBytes;
    PictureKey another = key;
    another.source = PictureKey::PathHash("/drawings/another.svg");
    if (file.size() % 2 == 0) {
      another.width = 480;
      another.height = static_cast<std::uint16_t>(3 + (file.size() % 61));
      another.levels = 4;
    } else {
      another.width = 100;
      another.height = static_cast<std::uint16_t>(60 + ((file.size() % 61) * 9));
      another.levels = 2;
    }
    const std::size_t anotherRow = PictureCache::RowBytesFor(another);
    Bytes kept(anotherRow * another.height);
    for (std::size_t at = 0; at < kept.size(); ++at) {
      kept[at] = static_cast<std::uint8_t>((at * 29) + (at >> 8U));
    }
    PictureCache bare(storage, kFolder);
    BN_FUZZ_CHECK(bare.BeginWrite(another) == PictureCacheStatus::kMisused &&
                      bare.BeginRead(another) == PictureCacheStatus::kMisused,
                  "a cache with no memory to gather in did not refuse");
    PictureCache beside(storage, kFolder);
    beside.GatherIn(memory);

    // Once its writing is abandoned partway through, it cannot be read.
    BN_FUZZ_CHECK(beside.BeginWrite(another) == PictureCacheStatus::kOk &&
                      beside.WriteRows(std::span(kept).first(2 * anotherRow)) == PictureCacheStatus::kOk,
                  "a picture could not be begun among the files there");
    beside.Close();
    BN_FUZZ_CHECK(beside.BeginRead(another) != PictureCacheStatus::kOk, "a picture given up part way was found whole");
    beside.Close();

    storage.written.clear();
    BN_FUZZ_CHECK(beside.BeginWrite(another) == PictureCacheStatus::kOk,
                  "a picture could not be kept among the files there");
    for (std::size_t at = 0; at < kept.size(); at += rowsAtATime * anotherRow) {
      const std::size_t count = std::min(rowsAtATime * anotherRow, kept.size() - at);
      BN_FUZZ_CHECK(beside.WriteRows(std::span(kept).subspan(at, count)) == PictureCacheStatus::kOk,
                    "a picture's rows could not be kept among the files there");
    }
    BN_FUZZ_CHECK(beside.FinishWrite() == PictureCacheStatus::kOk, "a picture could not be finished among the files");
    // The header's sector, the rows, and the header's sector again: each
    // write begins at the start of a sector, and is whole sectors except for
    // the last write of the rows.
    BN_FUZZ_CHECK(storage.written.size() >= 3, "a picture was kept in fewer writes than it can be");
    for (std::size_t call = 0; call < storage.written.size(); ++call) {
      BN_FUZZ_CHECK(storage.written[call].offset % sector == 0, "a write did not begin where a sector begins");
      BN_FUZZ_CHECK(call + 2 == storage.written.size() || storage.written[call].size % sector == 0,
                    "a write that is not the last of the rows was not whole sectors");
    }
    std::size_t found = 0;
    for (const auto& [path, entry] : storage.entries) {
      if (entry.data.size() == sector + kept.size() && Get32(entry.data, 16) == (another.source & 0xFFFFFFFFU) &&
          Get32(entry.data, 20) == (another.source >> 32U) && Get16(entry.data, 8) == another.width) {
        ++found;
        BN_FUZZ_CHECK(std::all_of(entry.data.begin() + 44, entry.data.begin() + static_cast<std::ptrdiff_t>(sector),
                                  [](std::uint8_t byte) { return byte == 0; }),
                      "what the header leaves of its sector is not nothing");
      }
    }
    BN_FUZZ_CHECK(found >= 1, "the picture kept is in no file");

    storage.reads.clear();
    Bytes back;
    PictureCacheStatus reading = beside.BeginRead(another);
    while (reading == PictureCacheStatus::kOk && beside.Rows() < another.height) {
      if (resuming && beside.Rows() > 0) {
        reading = LeaveAndResume(beside, another, rowsAtATime);
        if (reading != PictureCacheStatus::kOk) {
          break;
        }
      }
      Bytes piece(std::min<std::size_t>(rowsAtATime, another.height - beside.Rows()) * anotherRow);
      reading = beside.ReadRows(piece);
      back.insert(back.end(), piece.begin(), piece.end());
    }
    BN_FUZZ_CHECK(reading == PictureCacheStatus::kOk && back == kept,
                  "a picture kept among the files there was not read back the same");
    for (const auto& call : storage.reads) {
      BN_FUZZ_CHECK(call.offset % sector == 0, "a read did not begin where a sector begins");
      BN_FUZZ_CHECK(call.size % sector == 0 || call.offset + call.size == PictureCache::kHeaderBytes + kept.size(),
                    "a read of whole sectors did not end where a sector ends or the rows end");
    }
    // Stored unlisted, it is there only for the caller that has its mark.
    BN_FUZZ_CHECK(beside.BeginWrite(another) == PictureCacheStatus::kOk &&
                      beside.WriteRows(kept) == PictureCacheStatus::kOk &&
                      beside.FinishWrite(/*listed=*/false) == PictureCacheStatus::kOk,
                  "a picture could not be kept unlisted among the files there");
    const PictureCache::Mark stored = beside.Stored();
    BN_FUZZ_CHECK(beside.BeginRead(another) != PictureCacheStatus::kOk, "a search found an unlisted picture");
    back.assign(kept.size(), 0);
    BN_FUZZ_CHECK(beside.Resume(another, stored, 0) == PictureCacheStatus::kOk &&
                      beside.ReadRows(back) == PictureCacheStatus::kOk && back == kept,
                  "an unlisted picture was not read back the same");
    BN_FUZZ_CHECK(storage.OpenCount() == 0, "a file was left open once keeping had ended");
  }
  if (status != PictureCacheStatus::kOk) {
    return 0;
  }

  // Read to the end: the rows are the file's own, of the picture looked up.
  BN_FUZZ_CHECK(file.size() == PictureCache::kHeaderBytes + rows.size(), "the rows given are not the file's");
  BN_FUZZ_CHECK(std::equal(rows.begin(), rows.end(), file.begin() + PictureCache::kHeaderBytes),
                "the rows given are not the file's");
  BN_FUZZ_CHECK(KeyIn(file) == key, "a picture was given back that the header says is another");
  BN_FUZZ_CHECK(Get32(file, 32) == bn::core::Crc32(rows), "rows were given whose checksum is not the header's");

  // Stored again, they read back unchanged.
  bn::test::FakeStorage again;
  BN_FUZZ_CHECK(again.Start() == bn::core::StorageStatus::kOk, "the storage did not start");
  PictureCache other(again, kFolder);
  other.GatherIn(memory);
  BN_FUZZ_CHECK(other.BeginWrite(key) == PictureCacheStatus::kOk && other.WriteRows(rows) == PictureCacheStatus::kOk &&
                    other.FinishWrite() == PictureCacheStatus::kOk,
                "a picture read back could not be kept again");
  Bytes back(rows.size());
  BN_FUZZ_CHECK(other.BeginRead(key) == PictureCacheStatus::kOk && other.ReadRows(back) == PictureCacheStatus::kOk &&
                    back == rows,
                "a picture kept again was not read back the same");
  return 0;
}
