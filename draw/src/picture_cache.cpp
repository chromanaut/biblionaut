#include "draw/picture_cache.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <expected>
#include <optional>
#include <span>
#include <string_view>

#include "core/checksum.h"
#include "core/endian.h"

namespace bn::draw {

namespace {

// The first bytes of a file, and of a picture's header. The version of the
// format follows them.
constexpr std::array<std::uint8_t, 4> kFileMagic = {'B', 'N', 'P', 'F'};
constexpr std::array<std::uint8_t, 4> kPictureMagic = {'B', 'N', 'P', 'C'};
constexpr std::uint16_t kVersion = 1;

// Offsets in the file's header. The checksum is at kFileChecked, and covers the
// bytes before it. The rest of the sector is 0.
constexpr std::size_t kFileLists = 8;
constexpr std::size_t kFileOwner = 16;
constexpr std::size_t kFileChecked = 24;
// The offset of the checksum in a picture's header, which covers the bytes
// before it.
constexpr std::size_t kHeaderChecked = 48;
constexpr std::uint32_t kEntryBytes = 4;  // The size of a list's entry.
constexpr auto kSector = static_cast<std::uint32_t>(PictureCache::kSectorBytes);

// Returns whether `sector` begins with `magic` and the version, and whether the
// checksum at the offset `checked` is right for the bytes before it.
bool Whole(std::span<const std::uint8_t> sector, const std::array<std::uint8_t, 4>& magic,
           std::size_t checked) noexcept {
  return std::equal(magic.begin(), magic.end(), sector.begin()) && core::LoadLe16(sector, 4) == kVersion &&
         core::LoadLe32(sector, checked) == core::Crc32(sector.first(checked));
}

// Returns the position of the first picture in a file with `lists` lists.
constexpr std::uint32_t FirstPicture(std::uint32_t lists) noexcept { return kSector + (lists * kEntryBytes); }

static_assert(FirstPicture(PictureCache::kLeastLists) % kSector == 0);
static_assert(FirstPicture(PictureCache::kMostLists) == 33 * kSector);

// Ranks a status, so that a search can return the worst that it found.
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
  // Scale to the box's width, or to its height if the picture is then too high.
  std::uint64_t fitWidth = box.width;
  std::uint64_t fitHeight = std::uint64_t{height} * box.width / width;
  if (fitHeight > box.height) {
    fitWidth = std::uint64_t{width} * box.height / height;
    fitHeight = box.height;
  }
  return {.width = static_cast<std::uint32_t>(std::max<std::uint64_t>(fitWidth, 1)),
          .height = static_cast<std::uint32_t>(std::max<std::uint64_t>(fitHeight, 1))};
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
  if (file_ != core::kNoFile && (writable_ || !writing) && storage_.Size(file_)) {
    return PictureCacheStatus::kOk;
  }
  CloseFile();
  const std::expected<core::FileHandle, core::StorageStatus> opened =
      storage_.Open({path_.data(), pathBytes_}, writing ? core::OpenMode::kUpdate : core::OpenMode::kRead);
  if (!opened) {
    return opened.error() == core::StorageStatus::kNotFound ? PictureCacheStatus::kMissing
                                                            : PictureCacheStatus::kStoreFailed;
  }
  file_ = *opened;
  writable_ = writing;
  ++opened_;
  const std::expected<std::uint32_t, core::StorageStatus> size = storage_.Size(file_);
  if (!size) {
    CloseFile();
    return PictureCacheStatus::kStoreFailed;
  }
  const std::uint32_t bytes = *size;
  // The cache writes whole sectors, so a partial one at the end is damaged, and
  // the cache writes over it.
  const std::uint32_t whole = bytes - (bytes % kSector);
  if (whole != size_) {
    // The file is not as the cache left it. It may contain pictures up to its
    // end, so the cache adds the next one there.
    size_ = whole;
    end_ = whole;
  }
  const std::span<std::uint8_t> sector = buffer_.first(kSectorBytes);
  PictureCacheStatus status = PictureCacheStatus::kDamaged;  // If the lists or the header are incomplete.
  if (size_ >= FirstPicture(lists_)) {
    if (!ReadSector(0, sector)) {
      status = PictureCacheStatus::kStoreFailed;
    } else if (Whole(sector, kFileMagic, kFileChecked)) {
      const bool ours = core::LoadLe32(sector, kFileLists) == lists_ && core::LoadLe64(sector, kFileOwner) == owner_;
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
  const std::expected<core::FileHandle, core::StorageStatus> created = storage_.Open(path, core::OpenMode::kCreate);
  if (!created) {
    return PictureCacheStatus::kStoreFailed;
  }
  file_ = *created;
  writable_ = true;
  ++opened_;
  size_ = 0;
  // Write the header and empty lists. If a power loss interrupts this, the file
  // is too short for its lists, and OpenFile() rejects it.
  const std::uint32_t first = FirstPicture(lists_);
  std::ranges::fill(buffer_, std::uint8_t{0});
  std::ranges::copy(kFileMagic, buffer_.begin());
  core::StoreLe16(buffer_, 4, kVersion);
  core::StoreLe32(buffer_, kFileLists, lists_);
  core::StoreLe64(buffer_, kFileOwner, owner_);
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
  if (storage_.ReadAt(file_, at, sector) != sector.size()) {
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
  // The buffer is free here, because no rows are in it during a search.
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
      .source = core::LoadLe64(got, 16),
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
  // The result fits in the key's 16 bits, because it fits in the box.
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
  // Each picture must end before the next newer one in its list begins, at
  // `end`. Otherwise the list is damaged: it could form a loop, or a new copy
  // of one picture could overwrite the start of another.
  std::uint32_t end = size_;
  for (std::size_t look = 0; look < kLooks && at != 0; ++look) {
    const Held held = Look(at, end);
    if (held.status != PictureCacheStatus::kOk) {
      worsen(held.status);
      break;
    }
    found.newest = look == 0 ? at : found.newest;
    if (Is(held, key, wanted)) {
      if (found.copyAt == 0 && std::ranges::find(keep, at) == keep.end()) {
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
      worsen(PictureCacheStatus::kDamaged);  // An older copy may be listed.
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
  // The file is closed if it is missing or the cache cannot use it. In that
  // case, or if the file is full, begin with an empty file.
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

// The format of a picture's header. The rest of the sector is 0.
//
//   0  "BNPC"                16  source (8 bytes)
//   4  version (kVersion)    24  source's size
//   6  levels                28  source's last-modified time
//   8  width                 32  checksum of the rows
//  10  height                36  position of the previous picture in the list
//  12  turn                  40  the original's width, or 0 if not known
//  13  1 for an unlisted     44  the original's height, or 0
//      picture, else 0       48  checksum of bytes 0 to 47
//  14  list
void PictureCache::FillHeader(std::uint32_t crc, bool unlisted) noexcept {
  const std::span<std::uint8_t> sector = buffer_.first(kSectorBytes);
  std::ranges::fill(sector, std::uint8_t{0});
  std::ranges::copy(kPictureMagic, sector.begin());
  core::StoreLe16(sector, 4, kVersion);
  core::StoreLe16(sector, 6, key_.levels);
  core::StoreLe16(sector, 8, key_.width);
  core::StoreLe16(sector, 10, key_.height);
  sector[12] = key_.turn;
  sector[13] = unlisted ? 1 : 0;
  core::StoreLe16(sector, 14, key_.list);
  core::StoreLe64(sector, 16, key_.source);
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
    // The header is part of the first write, because the file cannot have a gap
    // before the rows. It is unlisted until all the rows are written, so that a
    // search does not find a copy that the cache has partly overwritten.
    FillHeader(0, /*unlisted=*/true);
    gathered_ = kSectorBytes;
  }
  crc_ = core::Crc32(rows, crc_);
  rows_ += static_cast<std::uint32_t>(rows.size() / rowBytes);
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
  // Fill the last sector with zeros.
  const std::size_t whole = ((gathered_ + kSectorBytes - 1) / kSectorBytes) * kSectorBytes;
  const std::span<std::uint8_t> rest = buffer_.first(whole).subspan(gathered_);
  std::ranges::fill(rest, std::uint8_t{0});
  gathered_ = whole;
  // If the buffer still holds the header and all the rows of a new picture, one
  // write is enough, because no list contains the picture yet. A picture that
  // replaces a copy is in a list, so its header must become valid only after
  // its rows are written.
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
  // The first read begins at the start of the sector that contains the next
  // row, and ReadRows() skips the bytes before the row.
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
  const std::uint64_t end = at_ + BytesOf(key_);
  for (std::span<std::uint8_t> left = rows; !left.empty();) {
    if (given_ == gathered_) {
      auto wanted = static_cast<std::size_t>(std::min<std::uint64_t>(buffer_.size(), end - position_));
      if (ahead_ != 0) {
        wanted = std::min(wanted, ahead_);
        ahead_ = 0;
      }
      const std::expected<std::size_t, core::StorageStatus> read =
          storage_.ReadAt(file_, position_, buffer_.first(wanted));
      if (!read) {
        CloseFile();
        return PictureCacheStatus::kStoreFailed;
      }
      if (wanted == 0 || *read != wanted) {
        CloseFile();
        return PictureCacheStatus::kDamaged;
      }
      position_ += static_cast<std::uint32_t>(wanted);
      gathered_ = wanted;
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
  // Do nothing if the picture is already unlisted, or if the file holds another
  // picture there, which is possible after Resume(). If storage fails, the next
  // read of the picture finds the damage again.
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
  // Limit the first read to the sectors with the next `nextRows` rows. The
  // minimum prevents an overflow of the product.
  if (nextRows != 0) {
    const std::size_t rows = std::min<std::size_t>(nextRows, key.height - mark.rows);
    ahead_ = (((skip_ + (RowBytesFor(key) * rows)) + kSectorBytes - 1) / kSectorBytes) * kSectorBytes;
  }
  return PictureCacheStatus::kOk;
}

}  // namespace bn::draw
