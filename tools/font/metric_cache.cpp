#include "font/metric_cache.h"

#include <algorithm>

#include "core/block_file.h"
#include "core/checksum.h"
#include "core/endian.h"
#include "font/size_metrics.h"

namespace bn::font_tool {
namespace {
// A borrowed buffer may still hold a different snapshot size.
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
constexpr std::size_t kBodySize = 10;  // Two reserved bytes in the checksummed header.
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
  return Available() && core::LoadLe32(bytes_, 0) == Magic(bytes_.size()) &&
         core::LoadLe16(bytes_, 4) == SizeMetrics::kRules && core::LoadLe16(bytes_, kBodySize) == bodySize_ &&
         bytes_[kFiles] <= kFonts && bytes_[kCount] <= Limit() && bytes_[kNext] < Limit() &&
         (bytes_[kCount] == Limit() || bytes_[kNext] == bytes_[kCount]);
}

void MetricCache::Clear() noexcept {
  if (Available()) {
    std::ranges::fill(bytes_, 0);
    core::StoreLe32(bytes_, 0, Magic(bytes_.size()));
    core::StoreLe16(bytes_, 4, SizeMetrics::kRules);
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
    // Full-size snapshots are also valid. Never look past the last
    // complete record in a short file, even with a correct checksum.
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
  // Never retry a failed write on every idle step. A later measurement
  // will schedule another save. A torn file is disposable.
  bytes_[kDirty] = 0;
  // An unfilled cache is a dense prefix. Once the cursor wraps,
  // every row is occupied, regardless of the replacement policy.
  const auto used = bytes_.first(kRows + kRecord * bytes_[kCount]);
  core::StoreLe32(used, 12, Checksum(used));
  core::BlockFile file({});
  return file.Open(card, path, core::OpenMode::kCreate) == core::StorageStatus::kOk && file.Write(used) && file.Sync();
}

// Share the full file checksum across sizes. Only the bounded header
// count indexes the dictionary, never a slot taken from a card record.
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
  // A checked picture carries exactly the metrics used to place it.
  // Leave the snapshot's slots for measurements that need FreeType.
  draw::StoredGlyph stored;
  if (!pictures_ || !draw::StoredGlyph::Read(pictures_->Find({font, glyph, size, SizeMetrics::kRules}), stored) ||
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
        // Carry recent use into the next save. A hit alone never writes.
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
    // At most one full sweep, even when every entry was reused.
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
    // Three built-ins today. Never reassign a slot under a live row.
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

}  // namespace bn::font_tool
