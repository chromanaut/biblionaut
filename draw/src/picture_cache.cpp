#include "draw/picture_cache.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <string_view>

#include "core/checksum.h"
#include "core/endian.h"

namespace bn::draw {

namespace {

// The bytes that a file and a picture's header begin with, and the version of
// the format that follows them.
constexpr std::array<std::uint8_t, 4> kFileMagic = {'B', 'N', 'P', 'F'};
constexpr std::array<std::uint8_t, 4> kPictureMagic = {'B', 'N', 'P', 'C'};
constexpr std::uint16_t kVersion = 1;

// Offsets in the file's header: how many lists, the owner, and the length of
// the checksummed part, which its checksum follows. The rest is 0.
constexpr std::size_t kFileLists = 8;
constexpr std::size_t kFileOwner = 16;
constexpr std::size_t kFileChecked = 24;
// The length of the checksummed part of a picture's header, which its checksum
// follows.
constexpr std::size_t kHeaderChecked = 48;
// The bytes of a list's entry.
constexpr std::uint32_t kEntryBytes = 4;
constexpr auto kSector = static_cast<std::uint32_t>(PictureCache::kSectorBytes);

void StoreLe64(std::span<std::uint8_t> bytes, std::size_t at, std::uint64_t value) noexcept {
  core::StoreLe32(bytes, at, static_cast<std::uint32_t>(value));
  core::StoreLe32(bytes, at + 4, static_cast<std::uint32_t>(value >> 32U));
}

std::uint64_t LoadLe64(std::span<const std::uint8_t> bytes, std::size_t at) noexcept {
  return std::uint64_t{core::LoadLe32(bytes, at)} | (std::uint64_t{core::LoadLe32(bytes, at + 4)} << 32U);
}

// Whether `sector` begins with `magic` and the version, and its checksum, which
// follows the first `checked` bytes, matches them.
bool Whole(std::span<const std::uint8_t> sector, const std::array<std::uint8_t, 4>& magic,
           std::size_t checked) noexcept {
  return std::equal(magic.begin(), magic.end(), sector.begin()) && core::LoadLe16(sector, 4) == kVersion &&
         core::LoadLe32(sector, checked) == core::Crc32(sector.first(checked));
}

// Where the first picture begins in a file of `lists` lists.
constexpr std::uint32_t FirstPicture(std::uint32_t lists) noexcept { return kSector + (lists * kEntryBytes); }

static_assert(FirstPicture(PictureCache::kLeastLists) % kSector == 0);
static_assert(FirstPicture(PictureCache::kMostLists) == 33 * kSector);

// How bad a status is, so that a search can return the worst of those it found.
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

PictureSize PictureSize::FittedTo(PictureSize box) const noexcept {
  // The box's width over the picture's, or its height over the picture's,
  // whichever is less.
  std::uint64_t fitWidth = box.width;
  std::uint64_t fitHeight = std::uint64_t{height} * box.width / width;
  if (fitHeight > box.height) {
    fitWidth = std::uint64_t{width} * box.height / height;
    fitHeight = box.height;
  }
  return {.width = static_cast<std::uint32_t>(std::max<std::uint64_t>(fitWidth, 1)),
          .height = static_cast<std::uint32_t>(std::max<std::uint64_t>(fitHeight, 1))};
}

std::uint64_t PictureKey::PathHash(std::string_view path) noexcept {
  std::uint64_t hash = 0xCBF29CE484222325ULL;
  for (const char c : path) {
    hash = (hash ^ static_cast<std::uint8_t>(c)) * 0x100000001B3ULL;
  }
  return hash;
}

void PictureCache::Use(std::string_view path, std::uint32_t pictures, std::uint64_t owner) noexcept {
  End();
  const std::uint32_t lists = ListsFor(pictures);
  if (pathBytes_ != 0 && std::string_view(path_.data(), pathBytes_) == path && lists == lists_ && owner == owner_) {
    return;
  }
  CloseFile();
  size_ = 0;
  end_ = 0;
  lists_ = lists;
  owner_ = owner;
  pathBytes_ = path.size() <= path_.size() ? path.size() : 0;
  std::copy_n(path.begin(), pathBytes_, path_.begin());
}

void PictureCache::GatherIn(std::span<std::uint8_t> buffer) noexcept {
  Close();
  buffer_ = buffer.first(buffer.size() - (buffer.size() % kSectorBytes));
  gathered_ = 0;
  given_ = 0;
}

void PictureCache::Settle() noexcept {
  End();
  if (writable_) {
    CloseFile();
  }
}

void PictureCache::Close() noexcept {
  End();
  CloseFile();
}

bool PictureCache::Ready(const PictureKey& key) const noexcept {
  return key.width > 0 && key.height > 0 && BitsFor(key.levels) != 0 && pathBytes_ != 0 &&
         buffer_.size() >= kSectorBytes && FirstPicture(lists_) + BytesOf(key) <= mostBytes_;
}

std::uint32_t PictureCache::EntryAt(const PictureKey& key) const noexcept {
  return kSector + ((key.list % lists_) * kEntryBytes);
}

std::uint64_t PictureCache::BytesOf(const PictureKey& key) noexcept {
  const std::uint64_t rows = std::uint64_t{RowBytesFor(key)} * key.height;
  return kHeaderBytes + (((rows + kSectorBytes - 1) / kSectorBytes) * kSectorBytes);
}

void PictureCache::CloseFile() noexcept {
  mode_ = Mode::kNone;
  if (file_ != core::kNoFile) {
    storage_.Close(file_);
    file_ = core::kNoFile;
  }
  writable_ = false;
}

PictureCacheStatus PictureCache::OpenFile(bool writing) noexcept {
  std::uint32_t bytes = 0;
  if (file_ != core::kNoFile && (writable_ || !writing) && storage_.Size(file_, bytes) == core::StorageStatus::kOk) {
    return PictureCacheStatus::kOk;
  }
  CloseFile();
  const core::StorageStatus opened =
      storage_.Open({path_.data(), pathBytes_}, writing ? core::OpenMode::kUpdate : core::OpenMode::kRead, file_);
  if (opened != core::StorageStatus::kOk) {
    file_ = core::kNoFile;
    return opened == core::StorageStatus::kNotFound ? PictureCacheStatus::kMissing : PictureCacheStatus::kStoreFailed;
  }
  writable_ = writing;
  ++opened_;
  if (storage_.Size(file_, bytes) != core::StorageStatus::kOk) {
    CloseFile();
    return PictureCacheStatus::kStoreFailed;
  }
  // The cache writes whole sectors. A file that ends partway through one is cut
  // short, and the cache writes over that part.
  const std::uint32_t whole = bytes - (bytes % kSector);
  if (whole != size_) {
    // Not the file as the cache left it, so any part of it can be a picture.
    size_ = whole;
    end_ = whole;
  }
  const std::span<std::uint8_t> sector = buffer_.first(kSectorBytes);
  PictureCacheStatus status = PictureCacheStatus::kDamaged;  // Without its lists, or without its header.
  if (size_ >= FirstPicture(lists_)) {
    if (!ReadSector(0, sector)) {
      status = PictureCacheStatus::kStoreFailed;
    } else if (Whole(sector, kFileMagic, kFileChecked)) {
      const bool ours = core::LoadLe32(sector, kFileLists) == lists_ && LoadLe64(sector, kFileOwner) == owner_;
      status = ours ? PictureCacheStatus::kOk : PictureCacheStatus::kOther;
    }
  }
  if (status != PictureCacheStatus::kOk) {
    CloseFile();
  }
  return status;
}

PictureCacheStatus PictureCache::MakeFile() noexcept {
  CloseFile();
  const std::string_view path(path_.data(), pathBytes_);
  if (const std::size_t slash = path.rfind('/'); slash != std::string_view::npos && slash != 0) {
    const core::StorageStatus made = core::MakeDirectories(storage_, {path_.data(), slash});
    if (made != core::StorageStatus::kOk && made != core::StorageStatus::kExists) {
      return PictureCacheStatus::kStoreFailed;
    }
  }
  if (storage_.Open(path, core::OpenMode::kCreate, file_) != core::StorageStatus::kOk) {
    file_ = core::kNoFile;
    return PictureCacheStatus::kStoreFailed;
  }
  writable_ = true;
  ++opened_;
  size_ = 0;
  // The header, and lists with no picture in them. A file cut short here has
  // fewer lists than its header says, and the cache starts it over.
  const std::uint32_t first = FirstPicture(lists_);
  std::fill(buffer_.begin(), buffer_.end(), std::uint8_t{0});
  std::copy(kFileMagic.begin(), kFileMagic.end(), buffer_.begin());
  core::StoreLe16(buffer_, 4, kVersion);
  core::StoreLe32(buffer_, kFileLists, lists_);
  StoreLe64(buffer_, kFileOwner, owner_);
  core::StoreLe32(buffer_, kFileChecked, core::Crc32(buffer_.first(kFileChecked)));
  for (std::uint32_t at = 0; at < first;) {
    const std::size_t count = std::min<std::size_t>(buffer_.size(), first - at);
    if (!Write(at, buffer_.first(count))) {
      return PictureCacheStatus::kStoreFailed;
    }
    std::fill_n(buffer_.begin(), kSectorBytes, std::uint8_t{0});
    at += static_cast<std::uint32_t>(count);
  }
  end_ = first;
  return PictureCacheStatus::kOk;
}

bool PictureCache::ReadSector(std::uint32_t at, std::span<std::uint8_t> sector) noexcept {
  std::size_t read = 0;
  if (storage_.ReadAt(file_, at, sector, read) != core::StorageStatus::kOk || read != sector.size()) {
    CloseFile();
    return false;
  }
  return true;
}

bool PictureCache::Write(std::uint32_t at, std::span<const std::uint8_t> bytes) noexcept {
  if (storage_.WriteAt(file_, at, bytes) != core::StorageStatus::kOk) {
    CloseFile();
    return false;
  }
  size_ = std::max(size_, at + static_cast<std::uint32_t>(bytes.size()));
  return true;
}

bool PictureCache::Sync() noexcept {
  if (storage_.Sync(file_) != core::StorageStatus::kOk) {
    CloseFile();
    return false;
  }
  return true;
}

PictureCache::Held PictureCache::Look(std::uint32_t at, std::uint32_t end) noexcept {
  Held held;
  if (at % kSector != 0 || at < FirstPicture(lists_) || at >= end) {
    held.status = PictureCacheStatus::kDamaged;
    return held;
  }
  // Read the header's whole sector into the buffer, which holds nothing here.
  const std::span<std::uint8_t> sector = buffer_.first(kSectorBytes);
  if (!ReadSector(at, sector)) {
    held.status = PictureCacheStatus::kStoreFailed;
    return held;
  }
  const std::span<const std::uint8_t> got(sector);
  if (!Whole(got, kPictureMagic, kHeaderChecked)) {
    held.status = PictureCacheStatus::kDamaged;
    return held;
  }
  held.key = {
      .source = LoadLe64(got, 16),
      .sourceSize = core::LoadLe32(got, 24),
      .sourceModified = core::LoadLe32(got, 28),
      .width = core::LoadLe16(got, 8),
      .height = core::LoadLe16(got, 10),
      .levels = core::LoadLe16(got, 6),
      .turn = got[12],
      .list = core::LoadLe16(got, 14),
  };
  held.unlisted = got[13] != 0;
  held.rowsCrc = core::LoadLe32(got, 32);
  held.before = core::LoadLe32(got, 36);
  held.original = {.width = core::LoadLe32(got, 40), .height = core::LoadLe32(got, 44)};
  held.status = at + BytesOf(held.key) <= end ? PictureCacheStatus::kOk : PictureCacheStatus::kDamaged;
  return held;
}

bool PictureCache::Is(const Held& held, const PictureKey& key, Wanted wanted) noexcept {
  if (wanted == Wanted::kExact) {
    return held.key == key;
  }
  if (!held.original.Known()) {
    return false;
  }
  // Neither side is longer than the box's.
  const PictureSize size = held.original.FittedTo({.width = key.width, .height = key.height});
  PictureKey fitted = key;
  fitted.width = static_cast<std::uint16_t>(size.width);
  fitted.height = static_cast<std::uint16_t>(size.height);
  return held.key == fitted;
}

PictureCache::Found PictureCache::Search(const PictureKey& key, Wanted wanted, bool writing,
                                         std::span<const std::uint32_t> keep) noexcept {
  Found found;
  found.status = OpenFile(writing);
  if (found.status != PictureCacheStatus::kOk) {
    return found;
  }
  found.status = PictureCacheStatus::kMissing;
  const auto worsen = [&found](PictureCacheStatus status) {
    if (Badness(status) > Badness(found.status)) {
      found.status = status;
    }
  };
  const std::uint32_t entryAt = EntryAt(key);
  const std::span<std::uint8_t> sector = buffer_.first(kSectorBytes);
  if (!ReadSector(entryAt - (entryAt % kSector), sector)) {
    found.status = PictureCacheStatus::kStoreFailed;
    return found;
  }
  std::uint32_t at = core::LoadLe32(sector, entryAt % kSector);
  // Every picture ends before the next one in its list begins. A list that says
  // otherwise is damaged: following it might never end, and storing one of its
  // pictures again in the same place might write over the next one.
  std::uint32_t end = size_;
  for (std::size_t look = 0; look < kLooks && at != 0; ++look) {
    const Held held = Look(at, end);
    if (held.status != PictureCacheStatus::kOk) {
      worsen(held.status);
      break;
    }
    found.newest = look == 0 ? at : found.newest;
    if (Is(held, key, wanted)) {
      if (found.copyAt == 0 && std::find(keep.begin(), keep.end(), at) == keep.end()) {
        found.copyAt = at;
        found.copyBefore = held.before;
      }
      if (!held.unlisted) {
        found.status = PictureCacheStatus::kOk;
        found.key = held.key;
        found.at = at;
        found.rowsCrc = held.rowsCrc;
        break;
      }
      worsen(PictureCacheStatus::kDamaged);  // A copy before this one can be listed.
    } else {
      worsen(PictureCacheStatus::kOther);
    }
    end = at;
    at = held.before;
  }
  return found;
}

PictureCacheStatus PictureCache::BeginWrite(const PictureKey& key, std::span<const std::uint32_t> keep,
                                            PictureSize original) noexcept {
  End();
  if (!Ready(key)) {
    return PictureCacheStatus::kMisused;
  }
  Found found = Search(key, Wanted::kExact, /*writing=*/true, keep);
  if (found.status == PictureCacheStatus::kStoreFailed) {
    return PictureCacheStatus::kStoreFailed;
  }
  // The search leaves the file closed if it is not there, or not one that the
  // cache can use. The other reason to make it anew is that it is full.
  if (file_ == core::kNoFile || (found.copyAt == 0 && end_ + BytesOf(key) > mostBytes_)) {
    if (MakeFile() != PictureCacheStatus::kOk) {
      return PictureCacheStatus::kStoreFailed;
    }
    found = {};
  }
  added_ = found.copyAt == 0;
  at_ = added_ ? end_ : found.copyAt;
  before_ = added_ ? found.newest : found.copyBefore;
  mode_ = Mode::kWriting;
  key_ = key;
  original_ = original;
  rows_ = 0;
  crc_ = 0;
  gathered_ = 0;
  position_ = at_;
  return PictureCacheStatus::kOk;
}

// A picture's header; the rest of its sector is 0.
//
//   0  "BNPC"                16  source (8 bytes)
//   4  version (kVersion)    24  source's size
//   6  levels                28  source's modified
//   8  width                 32  checksum of the rows
//  10  height                36  where the picture before it in its list begins
//  12  turn                  40  the original's width, or 0 if not known
//  13  1 for an unlisted     44  the original's height, or 0
//      picture, else 0       48  checksum of bytes 0 to 47
//  14  list
void PictureCache::FillHeader(std::uint32_t crc, bool unlisted) noexcept {
  const std::span<std::uint8_t> sector = buffer_.first(kSectorBytes);
  std::fill(sector.begin(), sector.end(), std::uint8_t{0});
  std::copy(kPictureMagic.begin(), kPictureMagic.end(), sector.begin());
  core::StoreLe16(sector, 4, kVersion);
  core::StoreLe16(sector, 6, key_.levels);
  core::StoreLe16(sector, 8, key_.width);
  core::StoreLe16(sector, 10, key_.height);
  sector[12] = key_.turn;
  sector[13] = unlisted ? 1 : 0;
  core::StoreLe16(sector, 14, key_.list);
  StoreLe64(sector, 16, key_.source);
  core::StoreLe32(sector, 24, key_.sourceSize);
  core::StoreLe32(sector, 28, key_.sourceModified);
  core::StoreLe32(sector, 32, crc);
  core::StoreLe32(sector, 36, before_);
  core::StoreLe32(sector, 40, original_.width);
  core::StoreLe32(sector, 44, original_.height);
  core::StoreLe32(sector, kHeaderChecked, core::Crc32(sector.first(kHeaderChecked)));
}

bool PictureCache::Flush() noexcept {
  if (gathered_ == 0) {
    return true;
  }
  if (!Write(position_, buffer_.first(gathered_))) {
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
  if (rows_ == 0 && !rows.empty()) {
    // The header goes in the same write as the first rows, because a file has no
    // gaps. It is unlisted until every row is there, so that no search finds a
    // copy whose rows are being written over.
    FillHeader(0, /*unlisted=*/true);
    gathered_ = kSectorBytes;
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
      return PictureCacheStatus::kStoreFailed;
    }
  }
  return PictureCacheStatus::kOk;
}

PictureCacheStatus PictureCache::FinishWrite(bool listed) noexcept {
  if (mode_ != Mode::kWriting || rows_ != key_.height) {
    return PictureCacheStatus::kMisused;
  }
  mode_ = Mode::kNone;
  // The rest of the rows, and zeros to the end of their last sector.
  const std::size_t whole = ((gathered_ + kSectorBytes - 1) / kSectorBytes) * kSectorBytes;
  const std::span<std::uint8_t> rest = buffer_.first(whole).subspan(gathered_);
  std::fill(rest.begin(), rest.end(), std::uint8_t{0});
  gathered_ = whole;
  // A new picture that the memory holds whole, header and all, takes one write:
  // no list leads to it yet. A copy's header must not be right before all of its
  // rows are.
  const bool inOneWrite = added_ && position_ == at_;
  if (inOneWrite) {
    FillHeader(crc_, !listed);
  }
  if (!Flush()) {
    return PictureCacheStatus::kStoreFailed;
  }
  const std::span<std::uint8_t> sector = buffer_.first(kSectorBytes);
  if (!inOneWrite) {
    FillHeader(crc_, !listed);
    if (!Write(at_, sector)) {
      return PictureCacheStatus::kStoreFailed;
    }
  }
  if (added_) {
    const std::uint32_t entry = EntryAt(key_) % kSector;
    const std::uint32_t sectorAt = EntryAt(key_) - entry;
    if (!ReadSector(sectorAt, sector)) {
      return PictureCacheStatus::kStoreFailed;
    }
    core::StoreLe32(sector, entry, at_);
    if (!Write(sectorAt, sector)) {
      return PictureCacheStatus::kStoreFailed;
    }
  }
  if (!Sync()) {
    return PictureCacheStatus::kStoreFailed;
  }
  if (added_) {
    end_ = static_cast<std::uint32_t>(at_ + BytesOf(key_));
  }
  return PictureCacheStatus::kOk;
}

void PictureCache::BeginRows(const PictureKey& key, const Mark& mark) noexcept {
  mode_ = Mode::kReading;
  key_ = key;
  at_ = mark.at;
  rows_ = mark.rows;
  crc_ = mark.crc;
  kept_ = mark.kept;
  gathered_ = 0;
  given_ = 0;
  ahead_ = 0;
  // The next row lies partway through a sector, as a rule: the first read
  // begins where that sector begins, and passes over the bytes before it.
  const std::size_t next = kHeaderBytes + (RowBytesFor(key) * mark.rows);
  skip_ = next % kSectorBytes;
  position_ = at_ + static_cast<std::uint32_t>(next - skip_);
}

PictureCache::Found PictureCache::BeginFound(const PictureKey& key, Wanted wanted) noexcept {
  End();
  Found found;
  if (!Ready(key)) {
    found.status = PictureCacheStatus::kMisused;
    return found;
  }
  found = Search(key, wanted, /*writing=*/false, {});
  if (found.status == PictureCacheStatus::kOk) {
    BeginRows(found.key, {.at = found.at, .rows = 0, .crc = 0, .kept = found.rowsCrc, .opened = opened_});
  }
  return found;
}

PictureCacheStatus PictureCache::BeginRead(const PictureKey& key) noexcept {
  return BeginFound(key, Wanted::kExact).status;
}

PictureCacheStatus PictureCache::BeginReadFitted(PictureKey& key) noexcept {
  const Found found = BeginFound(key, Wanted::kFitted);
  if (found.status == PictureCacheStatus::kOk) {
    key = found.key;
  }
  return found.status;
}

PictureCacheStatus PictureCache::ReadRows(std::span<std::uint8_t> rows) noexcept {
  const std::size_t rowBytes = RowBytesFor(key_);
  if (mode_ != Mode::kReading || rowBytes == 0 || rows.size() % rowBytes != 0 ||
      rows.size() / rowBytes > key_.height - rows_) {
    return PictureCacheStatus::kMisused;
  }
  // Copy the rows out of the buffer, and refill the buffer from storage when
  // it is empty: as many whole sectors as it holds, or the rest of the picture.
  const std::uint64_t end = at_ + BytesOf(key_);
  for (std::span<std::uint8_t> left = rows; !left.empty();) {
    if (given_ == gathered_) {
      auto wanted = static_cast<std::size_t>(std::min<std::uint64_t>(buffer_.size(), end - position_));
      if (ahead_ != 0) {
        wanted = std::min(wanted, ahead_);
        ahead_ = 0;
      }
      std::size_t read = 0;
      if (storage_.ReadAt(file_, position_, buffer_.first(wanted), read) != core::StorageStatus::kOk) {
        CloseFile();
        return PictureCacheStatus::kStoreFailed;
      }
      if (wanted == 0 || read != wanted) {
        CloseFile();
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
    End();
    if (crc_ != kept_) {
      Unlist();
      return PictureCacheStatus::kDamaged;
    }
  }
  return PictureCacheStatus::kOk;
}

void PictureCache::Unlist() noexcept {
  // If storage fails here, the next search finds the picture, and reading it
  // finds the damage, once more. Nor is there anything to do where the picture
  // is unlisted already, or where the mark was of a picture that is gone.
  const Held held = Look(at_, size_);
  if (held.status != PictureCacheStatus::kOk || held.unlisted || !(held.key == key_) || held.rowsCrc != kept_ ||
      OpenFile(/*writing=*/true) != PictureCacheStatus::kOk) {
    return;
  }
  before_ = held.before;
  original_ = held.original;
  FillHeader(kept_, /*unlisted=*/true);
  if (Write(at_, buffer_.first(kSectorBytes))) {
    static_cast<void>(Sync());
  }
}

std::optional<PictureCache::Mark> PictureCache::Where() const noexcept {
  if (mode_ != Mode::kReading) {
    return std::nullopt;
  }
  return Mark{.at = at_, .rows = rows_, .crc = crc_, .kept = kept_, .opened = opened_};
}

PictureCacheStatus PictureCache::Resume(const PictureKey& key, const Mark& mark, std::uint32_t nextRows) noexcept {
  End();
  if (!Ready(key) || mark.rows >= key.height) {
    return PictureCacheStatus::kMisused;
  }
  if (const PictureCacheStatus opened = OpenFile(/*writing=*/false); opened != PictureCacheStatus::kOk) {
    return opened;
  }
  if (mark.opened != opened_) {
    const Held held = Look(mark.at, size_);
    if (held.status != PictureCacheStatus::kOk) {
      return held.status;
    }
    if (!(held.key == key) || held.rowsCrc != mark.kept) {
      return PictureCacheStatus::kOther;
    }
  }
  BeginRows(key, mark);
  // The whole sectors that hold the rows the caller expects to read; no more
  // than the picture has left, so that the product fits.
  if (nextRows != 0) {
    const std::size_t rows = std::min<std::size_t>(nextRows, key.height - mark.rows);
    ahead_ = (((skip_ + (RowBytesFor(key) * rows)) + kSectorBytes - 1) / kSectorBytes) * kSectorBytes;
  }
  return PictureCacheStatus::kOk;
}

}  // namespace bn::draw
