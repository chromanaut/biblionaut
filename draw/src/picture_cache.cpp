#include "draw/picture_cache.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <string_view>

#include "core/checksum.h"
#include "core/endian.h"

namespace bn::draw {

namespace {

// The bytes that each file begins with, and the version of the format that
// follows them.
constexpr std::array<std::uint8_t, 4> kMagic = {'B', 'N', 'P', 'C'};
constexpr std::uint16_t kVersion = 4;
// Offsets in the header: the length of the checksummed part, and the end of
// its checksum, which is the last field the header records.
constexpr std::size_t kHeaderChecked = 40;
constexpr std::size_t kHeaderSaid = kHeaderChecked + 4;
// The first bytes of a header record what the picture is, and nothing else.
// They choose its home file, and so its places.
constexpr std::size_t kKeyBytes = 32;

// The header for `key`, with `crc` the checksum of its rows, `order` the
// time when the cache stored it, and whether it is `unlisted`. The rest of the
// header's sector is 0.
//
//   0  "BNPC"                16  source (8 bytes)
//   4  version (kVersion)    24  source's size
//   6  levels                28  source's modified
//   8  width                 32  checksum of the rows
//  10  height                36  order
//  12  turn                  40  checksum of bytes 0 to 39
//  13  1 for an unlisted
//      picture, else 0;
//      then 2 bytes of 0
std::array<std::uint8_t, kHeaderSaid> Header(const PictureKey& key, std::uint32_t crc, std::uint32_t order,
                                             bool unlisted) noexcept {
  std::array<std::uint8_t, kHeaderSaid> header{};
  std::copy(kMagic.begin(), kMagic.end(), header.begin());
  core::StoreLe16(header, 4, kVersion);
  core::StoreLe16(header, 6, key.levels);
  core::StoreLe16(header, 8, key.width);
  core::StoreLe16(header, 10, key.height);
  header[12] = key.turn;
  header[13] = unlisted ? 1 : 0;
  core::StoreLe32(header, 16, static_cast<std::uint32_t>(key.source));
  core::StoreLe32(header, 20, static_cast<std::uint32_t>(key.source >> 32U));
  core::StoreLe32(header, 24, key.sourceSize);
  core::StoreLe32(header, 28, key.sourceModified);
  core::StoreLe32(header, 32, crc);
  core::StoreLe32(header, 36, order);
  core::StoreLe32(header, kHeaderChecked, core::Crc32(std::span(header).first(kHeaderChecked)));
  return header;
}

// Whether the cache can store a picture with this key: at least one pixel,
// levels that the cache has a bit depth for, and a file of less than 4 GB.
bool Keepable(const PictureKey& key) noexcept {
  return key.width > 0 && key.height > 0 && PictureCache::BitsFor(key.levels) != 0 &&
         (std::uint64_t{PictureCache::RowBytesFor(key)} * key.height) + PictureCache::kHeaderBytes <= UINT32_MAX;
}

// Whether the cache stored `a` after `b`. The count may have wrapped around.
bool Later(std::uint32_t a, std::uint32_t b) noexcept { return a != b && a - b < 0x80000000U; }

// How bad a status found in a picture's places is, so that BeginRead() can
// return the worst of them.
int Badness(PictureCacheStatus status) noexcept {
  switch (status) {
    case PictureCacheStatus::kStoreFailed:
      return 3;
    case PictureCacheStatus::kDamaged:
      return 2;
    case PictureCacheStatus::kOther:
      return 1;
    default:
      return 0;
  }
}

}  // namespace

const char* PictureCacheStatusName(PictureCacheStatus status) noexcept {
  switch (status) {
    case PictureCacheStatus::kOk:
      return "ok";
    case PictureCacheStatus::kMissing:
      return "missing";
    case PictureCacheStatus::kOther:
      return "other";
    case PictureCacheStatus::kDamaged:
      return "damaged";
    case PictureCacheStatus::kStoreFailed:
      return "store failed";
    case PictureCacheStatus::kMisused:
      return "misused";
  }
  return "unknown";
}

std::uint64_t PictureKey::PathHash(std::string_view path) noexcept {
  std::uint64_t hash = 0xCBF29CE484222325ULL;
  for (const char c : path) {
    hash = (hash ^ static_cast<std::uint8_t>(c)) * 0x100000001B3ULL;
  }
  return hash;
}

PictureCache::PictureCache(core::Storage& storage, std::string_view folder) noexcept
    : storage_(storage), folder_(folder) {}

void PictureCache::GatherIn(std::span<std::uint8_t> buffer) noexcept {
  Close();
  buffer_ = buffer.first(buffer.size() - (buffer.size() % kSectorBytes));
  gathered_ = 0;
  given_ = 0;
}

std::size_t PictureCache::HomeOf(const PictureKey& key) noexcept {
  // The whole key chooses the home file, so that, for example, one picture
  // at two sizes need not have the same home file.
  const std::array<std::uint8_t, kHeaderSaid> header = Header(key, 0, 0, /*unlisted=*/false);
  return core::Crc32(std::span(header).first(kKeyBytes)) % kSlots;
}

std::string_view PictureCache::SlotPath(std::size_t home, std::size_t place) noexcept {
  const std::size_t slot = (home + place) % kSlots;
  constexpr std::string_view kDigits = "0123456789abcdef";
  std::copy(folder_.begin(), folder_.end(), path_.begin());
  std::size_t at = folder_.size();
  path_[at++] = '/';
  path_[at++] = kDigits[slot / 16];
  path_[at++] = kDigits[slot % 16];
  return {path_.data(), at};
}

void PictureCache::Close() noexcept {
  if (file_ != core::kNoFile) {
    storage_.Close(file_);
    file_ = core::kNoFile;
  }
  mode_ = Mode::kNone;
}

PictureCacheStatus PictureCache::DiscardSources(std::uint64_t first, std::uint64_t last) noexcept {
  Close();
  if (first > last || folder_.size() > kLongestFolder || buffer_.empty()) {
    return PictureCacheStatus::kMisused;
  }
  for (std::size_t slot = 0; slot < kSlots; ++slot) {
    const std::string_view path = SlotPath(slot, 0);
    const Held held = Look(path);
    Close();
    if (held.status == PictureCacheStatus::kStoreFailed) {
      return held.status;
    }
    if (held.status != PictureCacheStatus::kOk || held.key.source < first || held.key.source > last) {
      continue;
    }
    // A missing file ends the search in BeginRead(). Leave an empty file
    // instead, which BeginWrite() can reuse without hiding later pictures.
    if (storage_.Open(path, core::OpenMode::kCreate, file_) != core::StorageStatus::kOk) {
      return PictureCacheStatus::kStoreFailed;
    }
    const core::StorageStatus synced = storage_.Sync(file_);
    Close();
    if (synced != core::StorageStatus::kOk) {
      return PictureCacheStatus::kStoreFailed;
    }
  }
  return PictureCacheStatus::kOk;
}

PictureCache::Held PictureCache::Look(std::string_view path) noexcept {
  Held held;
  const core::StorageStatus opened = storage_.Open(path, core::OpenMode::kRead, file_);
  if (opened != core::StorageStatus::kOk) {
    Close();
    held.status =
        opened == core::StorageStatus::kNotFound ? PictureCacheStatus::kMissing : PictureCacheStatus::kStoreFailed;
    return held;
  }
  // Read the header's whole sector into the buffer, which holds nothing here.
  const std::span<std::uint8_t> header = buffer_.first(kHeaderBytes);
  std::size_t read = 0;
  if (storage_.ReadAt(file_, 0, header, read) != core::StorageStatus::kOk ||
      storage_.Size(file_, held.size) != core::StorageStatus::kOk) {
    Close();
    held.status = PictureCacheStatus::kStoreFailed;
    return held;
  }
  const std::span<const std::uint8_t> got(header);
  if (read != kHeaderBytes || !std::equal(kMagic.begin(), kMagic.end(), got.begin()) ||
      core::LoadLe16(got, 4) != kVersion ||
      core::LoadLe32(got, kHeaderChecked) != core::Crc32(got.first(kHeaderChecked))) {
    Close();
    held.status = PictureCacheStatus::kDamaged;
    return held;
  }
  held.status = PictureCacheStatus::kOk;
  held.key = {
      .source = std::uint64_t{core::LoadLe32(got, 16)} | (std::uint64_t{core::LoadLe32(got, 20)} << 32U),
      .sourceSize = core::LoadLe32(got, 24),
      .sourceModified = core::LoadLe32(got, 28),
      .width = core::LoadLe16(got, 8),
      .height = core::LoadLe16(got, 10),
      .levels = core::LoadLe16(got, 6),
      .turn = got[12],
  };
  held.unlisted = got[13] != 0;
  held.rowsCrc = core::LoadLe32(got, 32);
  held.order = core::LoadLe32(got, 36);
  if (!seen_ || Later(held.order, latest_)) {
    latest_ = held.order;
    seen_ = true;
  }
  return held;
}

PictureCacheStatus PictureCache::BeginWrite(const PictureKey& key, std::span<const PictureKey* const> keep) noexcept {
  Close();
  if (!Keepable(key) || folder_.size() > kLongestFolder || buffer_.empty()) {
    return PictureCacheStatus::kMisused;
  }
  const core::StorageStatus made = core::MakeDirectories(storage_, folder_);
  if (made != core::StorageStatus::kOk && made != core::StorageStatus::kExists) {
    return PictureCacheStatus::kStoreFailed;
  }
  // The order of the picture must be later than that of every picture in the
  // cache, not only of those in its own places: another picture's places can
  // hold this picture's file beside files that this search does not read. So
  // the first time, the cache reads the header of every file. A folder that
  // the cache has just made holds none.
  if (!surveyed_) {
    surveyed_ = true;
    if (made == core::StorageStatus::kExists) {
      // Where storage fails, the cache does not know the file's order. It
      // stops there, so that on a card that has stopped answering, this
      // reading costs one failed call and not kSlots, and reads every header
      // again before the next picture. The search of the picture's places,
      // below, still tries each of them.
      for (std::size_t slot = 0; surveyed_ && slot < kSlots; ++slot) {
        surveyed_ = Look(SlotPath(slot, 0)).status != PictureCacheStatus::kStoreFailed;
        Close();
      }
    }
  }
  // Choose a place: the one that already holds this picture, else the first
  // that holds no complete picture or an unlisted one, else the one stored
  // longest ago, and never one that the caller keeps. The cache never stores
  // a picture past a place with no file, so the search stops there.
  const std::size_t home = HomeOf(key);
  std::size_t own = kPlaces;
  std::size_t empty = kPlaces;
  std::size_t oldest = kPlaces;
  std::uint32_t oldestOrder = 0;
  for (std::size_t place = 0; place < kPlaces && own == kPlaces; ++place) {
    const Held held = Look(SlotPath(home, place));
    Close();
    if (held.status != PictureCacheStatus::kOk) {
      empty = std::min(empty, place);
      if (held.status == PictureCacheStatus::kMissing) {
        break;
      }
    } else if (std::any_of(keep.begin(), keep.end(),
                           [&held](const PictureKey* needed) { return *needed == held.key; })) {
      continue;
    } else if (held.key == key) {
      own = place;
    } else if (held.unlisted) {
      empty = std::min(empty, place);
    } else if (oldest == kPlaces || Later(oldestOrder, held.order)) {
      oldest = place;
      oldestOrder = held.order;
    }
  }
  const std::size_t chosen = own != kPlaces ? own : empty != kPlaces ? empty : oldest;
  if (chosen == kPlaces) {
    return PictureCacheStatus::kStoreFailed;
  }
  // The order is later than that of every header in the cache.
  order_ = seen_ ? latest_ + 1 : 0;
  // The header's sector stays empty until all the rows are written.
  const std::span<std::uint8_t> nothing = buffer_.first(kHeaderBytes);
  std::fill(nothing.begin(), nothing.end(), std::uint8_t{0});
  if (storage_.Open(SlotPath(home, chosen), core::OpenMode::kCreate, file_) != core::StorageStatus::kOk ||
      storage_.WriteAt(file_, 0, nothing) != core::StorageStatus::kOk) {
    Close();
    return PictureCacheStatus::kStoreFailed;
  }
  latest_ = order_;
  seen_ = true;
  mode_ = Mode::kWriting;
  key_ = key;
  place_ = static_cast<std::uint8_t>(chosen);
  rows_ = 0;
  crc_ = 0;
  gathered_ = 0;
  position_ = static_cast<std::uint32_t>(kHeaderBytes);
  return PictureCacheStatus::kOk;
}

bool PictureCache::WriteHeader(std::uint32_t crc, bool unlisted) noexcept {
  const std::array<std::uint8_t, kHeaderSaid> said = Header(key_, crc, order_, unlisted);
  const std::span<std::uint8_t> header = buffer_.first(kHeaderBytes);
  std::fill(header.begin(), header.end(), std::uint8_t{0});
  std::copy(said.begin(), said.end(), header.begin());
  return storage_.WriteAt(file_, 0, header) == core::StorageStatus::kOk;
}

bool PictureCache::Flush() noexcept {
  if (gathered_ == 0) {
    return true;
  }
  if (storage_.WriteAt(file_, position_, buffer_.first(gathered_)) != core::StorageStatus::kOk) {
    return false;
  }
  position_ += static_cast<std::uint32_t>(gathered_);
  gathered_ = 0;
  return true;
}

PictureCacheStatus PictureCache::WriteRows(std::span<const std::uint8_t> rows) noexcept {
  const std::size_t rowBytes = RowBytesFor(key_);
  if (mode_ != Mode::kWriting || rowBytes == 0 || rows.size() % rowBytes != 0 ||
      rows.size() / rowBytes > key_.height - rows_) {
    return PictureCacheStatus::kMisused;
  }
  crc_ = core::Crc32(rows, crc_);
  rows_ += static_cast<std::uint32_t>(rows.size() / rowBytes);
  // Copy the rows into the buffer, and write the buffer to storage each time
  // it is full: whole sectors, starting at a sector boundary.
  while (!rows.empty()) {
    const std::size_t count = std::min(rows.size(), buffer_.size() - gathered_);
    std::memcpy(buffer_.data() + gathered_, rows.data(), count);
    gathered_ += count;
    rows = rows.subspan(count);
    if (gathered_ == buffer_.size() && !Flush()) {
      Close();
      return PictureCacheStatus::kStoreFailed;
    }
  }
  return PictureCacheStatus::kOk;
}

PictureCacheStatus PictureCache::FinishWrite(bool listed) noexcept {
  if (mode_ != Mode::kWriting || rows_ != key_.height) {
    return PictureCacheStatus::kMisused;
  }
  // Write the rest of the rows, which is the only write that ends partway
  // through a sector, and then the header's sector.
  const bool written = Flush() && WriteHeader(crc_, !listed);
  Close();
  return written ? PictureCacheStatus::kOk : PictureCacheStatus::kStoreFailed;
}

PictureCacheStatus PictureCache::BeginRead(const PictureKey& key) noexcept {
  Close();
  if (!Keepable(key) || folder_.size() > kLongestFolder || buffer_.empty()) {
    return PictureCacheStatus::kMisused;
  }
  const std::size_t home = HomeOf(key);
  PictureCacheStatus worst = PictureCacheStatus::kMissing;
  for (std::size_t place = 0; place < kPlaces; ++place) {
    const Held held = Look(SlotPath(home, place));
    PictureCacheStatus found = held.status;
    if (found == PictureCacheStatus::kMissing) {
      break;  // The cache never stores a picture past a place with no file.
    }
    if (found == PictureCacheStatus::kOk) {
      if (!(held.key == key)) {
        found = PictureCacheStatus::kOther;
      } else if (held.unlisted) {
        // A place after this one can hold the same picture, listed.
        found = PictureCacheStatus::kDamaged;
      } else if (held.size != kHeaderBytes + (RowBytesFor(key) * key.height)) {
        // This picture, but incomplete. No other file lists it.
        Close();
        return PictureCacheStatus::kDamaged;
      } else {
        mode_ = Mode::kReading;
        key_ = key;
        rows_ = 0;
        crc_ = 0;
        kept_ = held.rowsCrc;
        order_ = held.order;
        unlisted_ = false;
        place_ = static_cast<std::uint8_t>(place);
        gathered_ = 0;
        given_ = 0;
        skip_ = 0;
        ahead_ = 0;
        position_ = static_cast<std::uint32_t>(kHeaderBytes);
        return PictureCacheStatus::kOk;
      }
      Close();
    }
    if (Badness(found) > Badness(worst)) {
      worst = found;
    }
  }
  return worst;
}

PictureCacheStatus PictureCache::ReadRows(std::span<std::uint8_t> rows) noexcept {
  const std::size_t rowBytes = RowBytesFor(key_);
  if (mode_ != Mode::kReading || rowBytes == 0 || rows.size() % rowBytes != 0 ||
      rows.size() / rowBytes > key_.height - rows_) {
    return PictureCacheStatus::kMisused;
  }
  // Copy the rows out of the buffer, and refill the buffer from storage when
  // it is empty: as many whole sectors as it holds, or the rest of the file.
  const auto end = static_cast<std::uint32_t>(kHeaderBytes + (rowBytes * key_.height));
  for (std::span<std::uint8_t> left = rows; !left.empty();) {
    if (given_ == gathered_) {
      std::size_t wanted = std::min<std::size_t>(buffer_.size(), end - position_);
      if (ahead_ != 0) {
        wanted = std::min(wanted, ahead_);
        ahead_ = 0;
      }
      std::size_t read = 0;
      if (storage_.ReadAt(file_, position_, buffer_.first(wanted), read) != core::StorageStatus::kOk) {
        Close();
        return PictureCacheStatus::kStoreFailed;
      }
      if (wanted == 0 || read != wanted) {
        Close();
        return PictureCacheStatus::kDamaged;
      }
      position_ += static_cast<std::uint32_t>(wanted);
      gathered_ = wanted;
      // A resumed read began at the start of the sector that holds its row.
      given_ = skip_;
      skip_ = 0;
    }
    const std::size_t count = std::min(left.size(), gathered_ - given_);
    std::memcpy(left.data(), buffer_.data() + given_, count);
    given_ += count;
    left = left.subspan(count);
  }
  crc_ = core::Crc32(rows, crc_);
  rows_ += static_cast<std::uint32_t>(rows.size() / rowBytes);
  if (rows_ == key_.height) {
    const bool whole = crc_ == kept_;
    Close();
    if (!whole) {
      Unlist();
    }
    return whole ? PictureCacheStatus::kOk : PictureCacheStatus::kDamaged;
  }
  return PictureCacheStatus::kOk;
}

void PictureCache::Unlist() noexcept {
  if (unlisted_) {
    return;
  }
  // If storage fails here, the next search finds the picture, and reading it
  // finds the damage, once more.
  if (storage_.Open(SlotPath(HomeOf(key_), place_), core::OpenMode::kUpdate, file_) == core::StorageStatus::kOk) {
    unlisted_ = WriteHeader(kept_, /*unlisted=*/true);
  }
  Close();
}

std::optional<PictureCache::Mark> PictureCache::Where() const noexcept {
  if (mode_ != Mode::kReading) {
    return std::nullopt;
  }
  return Mark{.place = place_, .rows = rows_, .crc = crc_, .kept = kept_};
}

PictureCacheStatus PictureCache::Resume(const PictureKey& key, const Mark& mark, std::uint32_t nextRows) noexcept {
  Close();
  if (!Keepable(key) || folder_.size() > kLongestFolder || buffer_.empty() || mark.place >= kPlaces ||
      mark.rows >= key.height) {
    return PictureCacheStatus::kMisused;
  }
  const Held held = Look(SlotPath(HomeOf(key), mark.place));
  if (held.status != PictureCacheStatus::kOk) {
    return held.status;
  }
  const std::size_t rowBytes = RowBytesFor(key);
  if (!(held.key == key) || held.rowsCrc != mark.kept) {
    Close();
    return PictureCacheStatus::kOther;
  }
  if (held.size != kHeaderBytes + (rowBytes * key.height)) {
    Close();
    return PictureCacheStatus::kDamaged;
  }
  mode_ = Mode::kReading;
  key_ = key;
  rows_ = mark.rows;
  crc_ = mark.crc;
  kept_ = mark.kept;
  order_ = held.order;
  unlisted_ = held.unlisted;
  place_ = mark.place;
  gathered_ = 0;
  given_ = 0;
  // The next row lies partway through a sector, as a rule: the first read
  // begins where that sector begins, and passes over the bytes before it.
  const std::size_t next = kHeaderBytes + (rowBytes * mark.rows);
  position_ = static_cast<std::uint32_t>(next - (next % kSectorBytes));
  skip_ = next - position_;
  // The whole sectors that hold the rows the caller expects to read; no more
  // than the picture has left, so that the product fits.
  ahead_ = 0;
  if (nextRows != 0) {
    const std::size_t needed = skip_ + (rowBytes * std::min<std::size_t>(nextRows, key.height - mark.rows));
    ahead_ = needed + ((kSectorBytes - (needed % kSectorBytes)) % kSectorBytes);
  }
  return PictureCacheStatus::kOk;
}

}  // namespace bn::draw
