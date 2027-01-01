#include "fonts/metric_cache.h"

#include <algorithm>

#include "core/block_file.h"
#include "core/checksum.h"
#include "core/endian.h"
#include "fonts/glyph_rules.h"

namespace bn::fonts {
namespace {
// Returns the magic number for a snapshot of this size. A buffer can still hold
// a snapshot of the other size.
constexpr std::uint32_t Magic(std::size_t bytes) noexcept {
  return bytes == MetricCache::kWideBytes ? 0x354D4E42U : 0x344D4E42U;  // BNM5 or BNM4
}
constexpr std::size_t kHeader = 16;
constexpr std::size_t kRecord = 12;
constexpr std::size_t kFonts = draw::BuiltinFace::kFiles.size();
constexpr std::size_t kRows = kHeader + kFonts * sizeof(std::uint32_t);
constexpr std::uint8_t kUsed = 0x80;
constexpr std::uint8_t kFileMask = 0x7F;
constexpr std::size_t kCount = 6;
constexpr std::size_t kNext = 7;
constexpr std::size_t kDirty = 8;
constexpr std::size_t kFiles = 9;
constexpr std::size_t kBodySize = 10;
static_assert(kRows + kRecord * MetricCache::kCapacity == MetricCache::kBytes);
static_assert((MetricCache::kWideBytes - kRows) / kRecord == MetricCache::kWideCapacity);
static_assert(MetricCache::kWideCapacity <= UINT8_MAX);

GlyphMetrics ReadMetrics(std::span<const std::uint8_t> bytes) noexcept {
  return {core::LoadLe16(bytes, 0),
          bytes[2],
          bytes[3],
          static_cast<std::int8_t>(bytes[4]),
          static_cast<std::int8_t>(bytes[5]),
          static_cast<std::int8_t>(bytes[6]),
          static_cast<std::int8_t>(bytes[7])};
}

std::uint32_t Checksum(std::span<const std::uint8_t> bytes) noexcept {
  return core::Crc32(bytes.subspan(kHeader), core::Crc32(bytes.first(12)));
}
}  // namespace

bool MetricCache::Ready() const noexcept {
  return Available() && core::LoadLe32(bytes_, 0) == Magic(bytes_.size()) && core::LoadLe16(bytes_, 4) == kGlyphRules &&
         core::LoadLe16(bytes_, kBodySize) == bodySize_ && bytes_[kFiles] <= kFonts && bytes_[kCount] <= Limit() &&
         bytes_[kNext] < Limit() && (bytes_[kCount] == Limit() || bytes_[kNext] == bytes_[kCount]);
}

void MetricCache::Clear() noexcept {
  if (Available()) {
    std::ranges::fill(bytes_, 0);
    core::StoreLe32(bytes_, 0, Magic(bytes_.size()));
    core::StoreLe16(bytes_, 4, kGlyphRules);
    core::StoreLe16(bytes_, kBodySize, bodySize_);
  }
}

bool MetricCache::Pending() const noexcept { return Ready() && bytes_[kDirty] != 0; }

std::size_t MetricCache::Count() const noexcept { return Ready() ? bytes_[kCount] : 0; }

bool MetricCache::Load(core::Storage& card, std::string_view path) noexcept {
  core::BlockFile file({});
  if (Available() && file.Open(card, path, core::OpenMode::kRead) == core::StorageStatus::kOk && file.Size() >= kRows &&
      file.Size() <= bytes_.size() && file.ReadAt(0, bytes_.first(file.Size())) && Ready() && !Pending() &&
      (file.Size() == kRows + kRecord * bytes_[kCount] || file.Size() == bytes_.size()) &&
      core::LoadLe32(bytes_, 12) == Checksum(bytes_.first(file.Size()))) {
    // Every record must refer to a font in the header.
    for (std::size_t i = 0; i < bytes_[kCount]; ++i) {
      if ((bytes_[kRows + i * kRecord + 3] & kFileMask) >= bytes_[kFiles]) {
        Clear();
        return false;
      }
    }
    return true;
  }
  Clear();
  return false;
}

bool MetricCache::Save(core::Storage& card, std::string_view path) noexcept {
  if (!Pending()) {
    return false;
  }
  // Clear this before the write, so that a failure is not repeated at every
  // idle step. The next new measurement causes another save.
  bytes_[kDirty] = 0;
  // The used rows are always the first ones, under every policy.
  const auto used = bytes_.first(kRows + kRecord * bytes_[kCount]);
  core::StoreLe32(used, 12, Checksum(used));
  core::BlockFile file({});
  return file.Open(card, path, core::OpenMode::kCreate) == core::StorageStatus::kOk && file.Write(used) && file.Sync();
}

// Returns the index of a font's checksum in the header, or the number of fonts
// if the header lacks it. A row stores this index instead of the checksum.
std::uint8_t MetricCache::FontSlot(std::uint32_t font) const noexcept {
  std::uint8_t slot = 0;
  while (slot < bytes_[kFiles] && core::LoadLe32(bytes_, kHeader + sizeof(std::uint32_t) * slot) != font) {
    ++slot;
  }
  return slot;
}

bool MetricCache::Find(std::uint32_t font, std::uint32_t glyph, std::uint16_t size,
                       GlyphMetrics& value) const noexcept {
  if (base_ && base_->Plan().Checksum() == font) {
    if (const auto bytes = base_->BaseMetrics(size, glyph); !bytes.empty()) {
      value = ReadMetrics(bytes);
      return true;
    }
  }
  if (FindRow(font, glyph, size, value)) {
    return true;
  }
  // Do not copy these into the snapshot, whose rows are for measurements that
  // would otherwise need FreeType.
  draw::StoredGlyph stored;
  if (!pictures_ || !draw::StoredGlyph::Read(pictures_->Find({font, glyph, size, kGlyphRules}), stored) ||
      stored.picture.empty()) {
    return false;
  }
  value = {stored.advance, stored.width, stored.height, stored.left, stored.top, stored.leftMoved, stored.rightMoved};
  return true;
}

bool MetricCache::FindRow(std::uint32_t font, std::uint32_t glyph, std::uint16_t size,
                          GlyphMetrics& value) const noexcept {
  const auto count = Count();
  if (count == 0) {
    return false;
  }
  const auto file = FontSlot(font);
  if (file == bytes_[kFiles]) {
    return false;
  }
  for (std::size_t i = 0; i < count; ++i) {
    const auto row = bytes_.subspan(kRows + i * kRecord, kRecord);
    if (core::LoadLe16(row, 0) == glyph && row[2] == size && (row[3] & kFileMask) == file) {
      value = ReadMetrics(row.subspan(4));
      if (policy_ == Policy::kSecondChance) {
        // This does not set kDirty, so a hit alone never causes a save.
        row[3] |= kUsed;
      }
      return true;
    }
  }
  return false;
}

std::size_t MetricCache::Victim() noexcept {
  const auto limit = Limit();
  for (;;) {
    const auto slot = bytes_[kNext];
    bytes_[kNext] = static_cast<std::uint8_t>((slot + 1U) % limit);
    if (bytes_[kCount] < limit) {
      ++bytes_[kCount];
      return slot;
    }
    // This clears each mark that it passes, so it ends within one sweep.
    auto& file = bytes_[kRows + slot * kRecord + 3];
    if (policy_ != Policy::kSecondChance || (file & kUsed) == 0) {
      return slot;
    }
    file &= kFileMask;
  }
}

void MetricCache::Remember(std::uint32_t font, std::uint32_t glyph, std::uint16_t size, GlyphMetrics value) noexcept {
  if (!Ready() || glyph > UINT16_MAX || size > UINT8_MAX) {
    return;
  }
  auto file = FontSlot(font);
  if (file == bytes_[kFiles]) {
    // The rows refer to the fonts in the header, so the header cannot replace a
    // font. Start an empty snapshot.
    if (file == kFonts) {
      Clear();
      file = 0;
    }
    core::StoreLe32(bytes_, kHeader + sizeof(std::uint32_t) * file, font);
    ++bytes_[kFiles];
  }
  const auto row = bytes_.subspan(kRows + Victim() * kRecord, kRecord);
  core::StoreLe16(row, 0, static_cast<std::uint16_t>(glyph));
  row[2] = static_cast<std::uint8_t>(size);
  row[3] = file;
  core::StoreLe16(row, 4, value.advance);
  row[6] = value.width;
  row[7] = value.height;
  row[8] = static_cast<std::uint8_t>(value.left);
  row[9] = static_cast<std::uint8_t>(value.top);
  row[10] = static_cast<std::uint8_t>(value.leftMoved);
  row[11] = static_cast<std::uint8_t>(value.rightMoved);
  bytes_[kDirty] = 1;
}

}  // namespace bn::fonts
