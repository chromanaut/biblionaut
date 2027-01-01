#include "fonts/card_glyphs.h"

#include <algorithm>
#include <new>
#include <utility>

#include "core/block_file.h"
#include "core/checksum.h"
#include "core/endian.h"
#include "draw/glyph_store.h"
#include "fonts/glyph_rules.h"
#include "fonts/runtime_face.h"

namespace bn::fonts {
namespace {

using Bytes = std::span<std::uint8_t>;
using View = std::span<const std::uint8_t>;
constexpr std::uint32_t kMagic = 0x34434E42;  // BNC4
constexpr std::size_t kHeader = 12;
constexpr auto kSector = CardGlyphs::kIndex;
constexpr auto kFirstSector = CardGlyphs::kFirst / kSector;
constexpr std::size_t kRange = 128;
constexpr std::size_t kSlotBytes = 6;
constexpr std::size_t kSlots = (kSector - kHeader - 4) / kSlotBytes;
constexpr std::size_t kStart = 16;
static_assert(kStart + kRange * 3 <= kSector - 4);

enum class Kind : std::uint8_t { kIndex = 1, kPictures = 2 };

struct Range {
  std::uint32_t font;
  std::uint32_t first;
  std::uint16_t size;
  draw::FaceRole role;

  static Range For(const auto& entry) noexcept {
    return {entry.font, entry.glyph & ~std::uint32_t{kRange - 1}, entry.pixels, entry.role};
  }
  bool operator==(const Range&) const = default;
  void Store(Bytes bytes, Kind kind) const noexcept {
    core::StoreLe32(bytes, 0, font);
    core::StoreLe32(bytes, 4, first);
    core::StoreLe16(bytes, 8, size);
    bytes[10] = std::to_underlying(role);
    bytes[11] = std::to_underlying(kind);
    core::StoreLe16(bytes, 12, kGlyphRules);
  }
  std::uint32_t Tag() const noexcept {
    std::array<std::uint8_t, 14> bytes{};
    Store(bytes, Kind::kIndex);
    return core::Crc32(bytes);
  }
  bool Matches(View bytes, Kind kind) const noexcept {
    std::array<std::uint8_t, 14> id{};
    Store(id, kind);
    return std::ranges::equal(bytes.first(id.size()), id);
  }
};

constexpr std::size_t kRecord = 6;
constexpr std::size_t kEnd = CardGlyphs::kGroup - 4;

void Seal(Bytes bytes) noexcept {
  core::StoreLe32(bytes, bytes.size() - 4, core::Crc32(bytes.first(bytes.size() - 4)));
}

bool Intact(View bytes) noexcept {
  return core::LoadLe32(bytes, bytes.size() - 4) == core::Crc32(bytes.first(bytes.size() - 4));
}

// The header has a byte for each of kBuckets values of a tag's low bits. Zero
// means one of the first kDirectory sectors, and any other value is a number,
// from one, in the list of added directory sectors.
constexpr std::size_t kBuckets = 128;
constexpr std::size_t kAdded = 10;
constexpr std::size_t kMap = 16;
constexpr std::size_t kPositions = kMap + kBuckets;
constexpr std::size_t kMaxAdded = kBuckets - CardGlyphs::kDirectory;
constexpr auto kLargestPair = 1 + CardGlyphs::kGroup / kSector;
static_assert(kPositions + 2 * kMaxAdded <= kSector - 4);

std::uint16_t AddedSector(View header, std::size_t i) noexcept { return core::LoadLe16(header, kPositions + 2 * i); }

bool LayoutValid(View header, std::uint16_t end) noexcept {
  const auto count = header[kAdded];
  if (count > kMaxAdded || std::ranges::any_of(header.subspan(kMap, kBuckets), [count](auto n) { return n > count; })) {
    return false;
  }
  // The largest pair must fit before the first added sector. Otherwise, the
  // ring could not return to its start.
  std::size_t minimum = kFirstSector + kLargestPair;
  for (std::size_t i = 0; i < count; ++i) {
    const auto sector = AddedSector(header, i);
    if (sector < minimum || sector >= end) {
      return false;
    }
    minimum = sector + 1U;
  }
  return true;
}

// Returns the sector for the next pair, which must be contiguous. Skips added
// directory sectors, which never move, and returns to the start of the ring at
// the limit.
std::uint16_t NextPair(View header, std::size_t length, std::size_t limit) noexcept {
  auto next = core::LoadLe16(header, 8);
  for (std::size_t i = 0; i < header[kAdded]; ++i) {
    const auto sector = AddedSector(header, i);
    if (sector >= next && sector < next + length) {
      next = static_cast<std::uint16_t>(sector + 1);
    }
  }
  return next + length <= limit ? next : static_cast<std::uint16_t>(kFirstSector);
}

// Returns whether the header is valid. It holds the magic number, kGlyphRules,
// the number of sectors, the next sector to write, the number of added
// directory sectors, and a generation that each save increases.
bool Valid(View header, std::size_t size, std::size_t limit) noexcept {
  const auto end = core::LoadLe16(header, 6);
  const auto next = core::LoadLe16(header, 8);
  return size <= limit && size == end * kSector && next >= kFirstSector && next <= end &&
         core::LoadLe32(header, 0) == kMagic && core::LoadLe16(header, 4) == kGlyphRules && Intact(header) &&
         LayoutValid(header, end);
}

std::uint32_t Offset(std::size_t sector) noexcept { return static_cast<std::uint32_t>(sector * kSector); }

std::uint16_t Directory(View header, std::uint32_t tag) noexcept {
  const auto index = header[kMap + tag % kBuckets];
  return index == 0 ? static_cast<std::uint16_t>(1 + tag % CardGlyphs::kDirectory) : AddedSector(header, index - 1U);
}

// An entry need not store the tag's low three bits, because they already select
// the directory sector. In their place, it stores the length of the group after
// the index sector, in sectors minus one.
constexpr std::uint32_t kLengthMask = CardGlyphs::kDirectory - 1;
static_assert(CardGlyphs::kDirectory == 8 && CardGlyphs::kGroup == 8 * kSector);

bool DirectoryValid(View dir, std::uint16_t number) noexcept {
  return core::LoadLe32(dir, 0) == kMagic && core::LoadLe16(dir, 4) == number && dir[6] < kSlots && Intact(dir);
}

std::size_t Slot(View dir, std::uint32_t tag) noexcept {
  for (std::size_t i = 0; i < kSlots; ++i) {
    const auto at = kHeader + i * kSlotBytes;
    if ((core::LoadLe32(dir, at) & ~kLengthMask) == (tag & ~kLengthMask) && core::LoadLe16(dir, at + 4) != 0) {
      return at;
    }
  }
  return 0;
}

void StartDirectory(Bytes dir, std::uint16_t number) noexcept {
  std::ranges::fill(dir, 0);
  core::StoreLe32(dir, 0, kMagic);
  core::StoreLe16(dir, 4, number);
}

std::size_t Insert(Bytes dir) noexcept {
  const auto slot = kHeader + kSlotBytes * dir[6];
  dir[6] = static_cast<std::uint8_t>((dir[6] + 1U) % kSlots);
  return slot;
}

// Moves half of the buckets of a directory sector to `sibling`, which becomes
// sector `sector`. `tag` stays in `dir`. Returns false if the sector has only
// one bucket, or if the header has no room for another added sector.
bool Split(Bytes header, Bytes dir, Bytes sibling, std::uint32_t tag, std::uint16_t sector) noexcept {
  const auto number = Directory(header, tag);
  // Find the lowest bit whose two values still share this sector.
  std::uint32_t bit = CardGlyphs::kDirectory;
  while (bit < kBuckets && Directory(header, tag ^ bit) != number) {
    bit *= 2;
  }
  if (bit == kBuckets || header[kAdded] >= kMaxAdded) {
    return false;
  }

  StartDirectory(sibling, sector);
  std::size_t kept = 0;
  for (std::size_t i = 0; i < kSlots; ++i) {
    const auto at = kHeader + i * kSlotBytes;
    if (core::LoadLe16(dir, at + 4) == 0) {
      continue;
    }
    if (((core::LoadLe32(dir, at) ^ tag) & bit) != 0) {
      std::ranges::copy(dir.subspan(at, kSlotBytes), sibling.subspan(Insert(sibling)).begin());
    } else {
      if (kept != i) {
        std::ranges::copy(dir.subspan(at, kSlotBytes), dir.subspan(kHeader + kept * kSlotBytes).begin());
      }
      ++kept;
    }
  }
  std::ranges::fill(dir.subspan(kHeader + kept * kSlotBytes), 0);
  dir[6] = static_cast<std::uint8_t>(kept % kSlots);
  Seal(sibling);
  core::StoreLe16(header, kPositions + std::size_t{2} * header[kAdded], sector);
  ++header[kAdded];
  for (std::uint32_t i = 0; i < kBuckets; ++i) {
    if (((i ^ tag) & bit) != 0 && Directory(header, i) == number) {
      header[kMap + i] = header[kAdded];
    }
  }
  return true;
}

// Returns whether the records of a group end exactly at its stored length.
bool Complete(View records) noexcept {
  while (records.size() >= kRecord) {
    const auto bytes = core::LoadLe16(records, 4);
    if (bytes > records.size() - kRecord || bytes <= draw::StoredGlyph::kHeadBytes) {
      return false;
    }
    records = records.subspan(kRecord + bytes);
  }
  return records.empty();
}

std::size_t Pointer(std::uint32_t glyph) noexcept { return kStart + 3 * (glyph % kRange); }

bool Read(core::BlockFile& file, std::uint32_t at, Bytes bytes, CardGlyphs::Counts& counts) noexcept {
  ++counts.reads;
  if (!file.ReadAt(at, bytes)) {
    return false;
  }
  counts.readBytes += static_cast<unsigned>(bytes.size());
  return true;
}

bool Write(core::BlockFile& file, std::uint32_t at, View bytes, CardGlyphs::Counts& counts) noexcept {
  if (!file.Seek(at) || !file.Write(bytes)) {
    return false;
  }
  counts.written += static_cast<unsigned>(bytes.size());
  return true;
}

}  // namespace

void CardGlyphs::IndexCache::Configure(std::size_t pages) noexcept {
  pages = std::min<std::size_t>(pages, 64);
  pages_.reset(pages == 0 ? nullptr : new (std::nothrow) Sector[pages]);
  capacity_ = pages_ ? pages : 0;
}

void CardGlyphs::IndexCache::Reset(std::uint32_t generation) noexcept {
  for (std::size_t i = 0; i < capacity_; ++i) {
    pages_[i].number = 0;
  }
  generation_ = generation;
}

bool CardGlyphs::Enabled() const noexcept {
  return scratch_.size() >= kScratch && limit_ >= kFirstSector * kSector + kSector + kGroup &&
         limit_ <= UINT16_MAX * kSector;
}

CardGlyphs::Counts CardGlyphs::Load(PageGlyphs& page, Reads reads) noexcept {
  Counts counts;
  if (page.Totals().misses == 0 || !Enabled()) {
    return counts;
  }
  const auto header = scratch_.first(kSector);
  const auto dir = scratch_.subspan(kSector, kSector);
  const auto window = scratch_.subspan(2 * kSector, kSector + kGroup);
  const auto leaf = window.first(kSector);
  const auto group = window.subspan(kSector);
  core::BlockFile file({});
  if (file.Open(card_, path_, core::OpenMode::kRead) != core::StorageStatus::kOk || file.Size() < kSector ||
      !Read(file, 0, header, counts) || !Valid(header, file.Size(), limit_)) {
    return counts;
  }
  const auto generation = core::LoadLe32(header, 12);
  if (cache_ && cache_->generation_ != generation) {
    cache_->Reset(generation);
  }
  const auto readIndex = [&](std::uint16_t number, Bytes bytes, std::size_t& extra) {
    auto* cached = cache_ && cache_->capacity_ ? &cache_->pages_[number % cache_->capacity_] : nullptr;
    if (cached && cached->number == number) {
      ++counts.cached;
      extra = 0;
      std::ranges::copy(cached->data, bytes.begin());
      return true;
    }
    if (!Read(file, Offset(number), bytes.first(kSector + extra), counts)) {
      return false;
    }
    if (cached) {
      cached->number = number;
      std::ranges::copy(bytes.first(kSector), cached->data.begin());
    }
    if (extra != 0) {
      ++counts.joined;
      counts.unusedBytes += static_cast<unsigned>(extra);
    }
    return true;
  };
  const auto end = core::LoadLe16(header, 6);
  for (std::size_t i = 0; i < page.Count(); ++i) {
    page.At(i).checked = false;
  }
  // Visit each range that the page needs once. Its index has a pointer for
  // every glyph, so the loop reads only groups that have a glyph that the page
  // needs.
  std::uint16_t current = 0;
  for (std::size_t i = 0; i < page.Count() && page.Totals().misses != 0; ++i) {
    const auto& entry = page.At(i);
    if (!entry.needed || entry.checked || !entry.Picture().empty()) {
      continue;
    }
    const auto range = Range::For(entry);
    const auto tag = range.Tag();
    const auto number = Directory(header, tag);
    std::size_t extra = 0;
    if (number != current) {
      if (!readIndex(number, dir, extra)) {
        break;
      }
      current = number;
    }
    const auto slot = DirectoryValid(dir, number) ? Slot(dir, tag) : 0;
    const auto sector = slot == 0 ? std::uint16_t{0} : core::LoadLe16(dir, slot + 4);
    const auto wanted = [&](const auto& item) {
      return item.needed && item.Picture().empty() && Range::For(item) == range;
    };
    // Read the group in the same transfer only if the page needs at least two
    // glyphs from the range. A single glyph may be in another group.
    if (reads == Reads::kJoined && sector >= kFirstSector) {
      const auto hint = (core::LoadLe32(dir, slot) & kLengthMask) + 1;
      if (sector + 1U + hint <= end) {
        for (std::size_t j = i + 1; j < page.Count(); ++j) {
          if (wanted(page.At(j))) {
            extra = hint * kSector;
            break;
          }
        }
      }
    }
    const bool present = sector >= kFirstSector && sector < end && readIndex(sector, window, extra) &&
                         range.Matches(leaf, Kind::kIndex) && Intact(leaf);
    if (file.Failed()) {
      break;
    }
    const auto consume = [&](std::uint16_t position, std::size_t sectors, bool adjacent) {
      // Clear every pointer to this group, so that a damaged group costs only
      // one read.
      for (std::size_t p = kStart; p < kStart + 3 * kRange; p += 3) {
        if (core::LoadLe16(leaf, p) == position) {
          core::StoreLe16(leaf, p, 0);
        }
      }
      const auto data = group.first(sectors * kSector);
      if (adjacent) {
        counts.unusedBytes -= static_cast<unsigned>(extra);
      } else if (!Read(file, Offset(position), data, counts)) {
        return;
      }
      ++counts.groups;
      const auto length = core::LoadLe16(data, 14);
      if (length < kStart || length > data.size() - 4 || !range.Matches(data, Kind::kPictures) || !Intact(data) ||
          !Complete(data.subspan(kStart, length - kStart))) {
        return;
      }
      std::size_t cursor = kStart;
      while (cursor + kRecord <= length) {
        const auto glyph = core::LoadLe32(data, cursor);
        const auto bytes = core::LoadLe16(data, cursor + 4);
        cursor += kRecord;
        draw::StoredGlyph stored;
        if (glyph / kRange != range.first / kRange || bytes > length - cursor ||
            !draw::StoredGlyph::Read(data.subspan(cursor, bytes), stored)) {
          break;
        }
        const draw::GlyphKey key{.font = range.font, .glyph = glyph, .size = range.size, .rules = kGlyphRules};
        if (page.Supply(key, range.role, stored)) {
          ++counts.hits;
        }
        cursor += bytes;
      }
    };
    // Use the group that came with the index first, because reading another
    // group overwrites it.
    if (present && extra != 0) {
      for (std::size_t j = i; j < page.Count(); ++j) {
        const auto& item = page.At(j);
        const auto at = Pointer(item.glyph);
        const auto position = core::LoadLe16(leaf, at);
        if (position == sector + 1 && leaf[at + 2] * kSector == extra && wanted(item)) {
          consume(position, leaf[at + 2], true);
          break;
        }
      }
    }
    for (std::size_t j = i; j < page.Count(); ++j) {
      auto& requested = page.At(j);
      if (!wanted(requested)) {
        continue;
      }
      requested.checked = true;
      if (!present) {
        continue;
      }
      const auto at = Pointer(requested.glyph);
      const auto position = core::LoadLe16(leaf, at);
      const auto sectors = leaf[at + 2];
      if (position > kFirstSector && sectors != 0 && sectors <= kGroup / kSector && position + sectors <= end) {
        consume(position, sectors, false);
        if (file.Failed()) {
          return counts;
        }
      }
    }
  }
  return counts;
}

CardGlyphs::Counts CardGlyphs::Save(PageGlyphs& page, Growth growth) noexcept {
  Counts counts;
  if (page.Pending() == 0 || !Enabled()) {
    return counts;
  }
  const auto header = scratch_.first(kSector);
  const auto dir = scratch_.subspan(kSector, kSector);
  const auto leaf = scratch_.subspan(2 * kSector, kSector);
  const auto group = scratch_.subspan(3 * kSector, kGroup);
  core::BlockFile file({});
  const auto opened = file.Open(card_, path_, core::OpenMode::kUpdate);
  if (opened != core::StorageStatus::kOk && opened != core::StorageStatus::kNotFound) {
    return counts;
  }
  if (file.Size() >= kSector && !Read(file, 0, header, counts)) {
    return counts;
  }
  const bool fresh = file.Size() < kSector || !Valid(header, file.Size(), limit_);
  if (cache_) {
    cache_->Reset(0);
  }
  if (fresh) {
    if (file.Open(card_, path_, core::OpenMode::kCreate) != core::StorageStatus::kOk) {
      return counts;
    }
    const auto empty = scratch_.first(kFirstSector * kSector);
    std::ranges::fill(empty, 0);
    if (!Write(file, 0, empty, counts)) {
      return counts;
    }
    core::StoreLe32(header, 0, kMagic);
    core::StoreLe16(header, 4, kGlyphRules);
    core::StoreLe16(header, 6, kFirstSector);
    core::StoreLe16(header, 8, kFirstSector);
  }

  std::ranges::fill(group, 0);
  std::size_t at = kStart;
  unsigned packed = 0;
  Range range{};
  for (std::size_t i = 0; i < page.Count(); ++i) {
    auto& entry = page.At(i);
    if (!entry.pending) {
      continue;
    }
    const auto length = entry.head.size() + entry.Picture().size();
    if (kRecord + length > kEnd - kStart) {
      entry.pending = false;
      --page.pending_;
      continue;
    }
    if (packed == 0) {
      range = Range::For(entry);
      range.Store(group, Kind::kPictures);
    }
    if (Range::For(entry) != range || kRecord + length > kEnd - at) {
      continue;
    }
    core::StoreLe32(group, at, entry.glyph);
    core::StoreLe16(group, at + 4, static_cast<std::uint16_t>(length));
    at += kRecord;
    std::ranges::copy(entry.head, group.subspan(at).begin());
    at += entry.head.size();
    std::ranges::copy(entry.Picture(), group.subspan(at).begin());
    at += entry.Picture().size();
    entry.pending = false;
    --page.pending_;
    ++packed;
  }
  if (packed == 0) {
    return counts;
  }
  core::StoreLe16(group, 14, static_cast<std::uint16_t>(at));
  const auto sectors = (at + 4 + kSector - 1) / kSector;
  const auto data = group.first(sectors * kSector);
  Seal(data);
  counts.payload = static_cast<unsigned>(at - kStart);
  counts.padding = static_cast<unsigned>(data.size() - at - 4);

  const auto tag = range.Tag();
  const auto number = Directory(header, tag);
  if (!fresh && !Read(file, Offset(number), dir, counts)) {
    return counts;
  }
  if (fresh || !DirectoryValid(dir, number)) {
    StartDirectory(dir, number);
  }
  const auto end = core::LoadLe16(header, 6);
  auto slot = Slot(dir, tag);
  const auto old = slot == 0 ? std::uint16_t{0} : core::LoadLe16(dir, slot + 4);
  const bool exists = old >= kFirstSector && old < end;
  if (exists && !Read(file, Offset(old), leaf, counts)) {
    return counts;
  }
  if (!exists || !range.Matches(leaf, Kind::kIndex) || !Intact(leaf)) {
    std::ranges::fill(leaf, 0);
    range.Store(leaf, Kind::kIndex);
  }
  const auto next = NextPair(header, 1 + sectors, limit_ / kSector);
  // Clear this range's pointers to groups that the new pair overwrites. Other
  // ranges can keep such pointers, so Load() checks every group.
  auto after = static_cast<std::uint16_t>(next + 1 + sectors);
  for (std::size_t p = kStart; p < kStart + 3 * kRange; p += 3) {
    const auto position = core::LoadLe16(leaf, p);
    if (position < after && position + leaf[p + 2] > next) {
      core::StoreLe16(leaf, p, 0);
    }
  }
  for (std::size_t pos = kStart; pos < at;) {
    const auto pointer = Pointer(core::LoadLe32(group, pos));
    core::StoreLe16(leaf, pointer, static_cast<std::uint16_t>(next + 1));
    leaf[pointer + 2] = static_cast<std::uint8_t>(sectors);
    pos += kRecord + core::LoadLe16(group, pos + 4);
  }
  Seal(leaf);
  if (!Write(file, Offset(next), scratch_.subspan(2 * kSector, kSector + data.size()), counts)) {
    return counts;
  }
  if (slot == 0) {
    // Add a directory sector only at the end of the file. After the file
    // reaches its limit, Insert() replaces entries in the sectors that exist.
    const auto probe = growth == Growth::kOnCollision ? kHeader : kHeader + kSlotBytes * dir[6];
    if (growth != Growth::kFixed && core::LoadLe16(dir, probe + 4) != 0 && next == end &&
        after >= kFirstSector + kLargestPair && after < limit_ / kSector && Split(header, dir, leaf, tag, after)) {
      if (!Write(file, Offset(after), leaf, counts)) {
        return counts;
      }
      ++after;
      ++counts.splits;
    }
    slot = Insert(dir);
  }
  core::StoreLe32(dir, slot, (tag & ~kLengthMask) | static_cast<std::uint32_t>(sectors - 1));
  core::StoreLe16(dir, slot + 4, next);
  Seal(dir);
  core::StoreLe16(header, 6, std::max(end, after));
  core::StoreLe16(header, 8, after);
  core::StoreLe32(header, 12, core::LoadLe32(header, 12) + 1U);
  Seal(header);
  if (Write(file, Offset(number), dir, counts) && Write(file, 0, header, counts) && file.Sync()) {
    counts.saved = packed;
    counts.groups = 1;
  }
  return counts;
}

}  // namespace bn::fonts
