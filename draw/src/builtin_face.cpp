#include "draw/builtin_face.h"

#include <algorithm>
#include <optional>

#include "core/checksum.h"
#include "core/endian.h"

namespace bn::draw {

std::uint32_t BuiltinFace::FileChecks::Checksum(const core::ByteMap& partition, std::size_t index,
                                                std::span<const std::uint8_t> file) noexcept {
  if (partition_ != &partition) {
    // A worker may still borrow an older face after the cache moved
    // to another pack. Leave the newer directory and checks intact.
    return core::Crc32(file);
  }
  auto& known = entries_[index];
  if (known.bytes != file.size()) {
    known = {file.size(), core::Crc32(file)};
  }
  return known.checksum;
}

BuiltinFace::MappedFont::MappedFont(const BuiltinFace& face) noexcept : bytes_(face.plan_.Font()) {
  if (!face.checks_) {
    return;
  }
  const auto file = face.partition_->Map(face.page_ * kPageBytes + kHeaderBytes, face.fileBytes_);
  if (file.empty()) {
    return;
  }
  if (face.checks_->Checksum(*face.partition_, face.index_, file) != face.plan_.Checksum()) {
    face.partition_->Unmap(file);
    return;
  }
  owner_ = face.partition_;
  bytes_ = file;
}

BuiltinFace::MappedFont::~MappedFont() {
  if (owner_) {
    owner_->Unmap(bytes_);
  }
}

FontStatus BuiltinFace::TryOpen(core::ByteMap& partition, FaceId id, FileChecks* checks) noexcept {
  return OpenImpl(partition, id, checks, std::nullopt);
}

FontStatus BuiltinFace::TryOpenPlan(core::ByteMap& partition, FaceId id, FileChecks& checks,
                                    std::uint32_t expected) noexcept {
  return OpenImpl(partition, id, &checks, expected);
}

bool BuiltinFace::CanStoreSources(core::ByteMap& partition) noexcept {
  Location first{};
  return partition.Size() == kPartitionBytes && Locate(partition, 0, nullptr, first, kSourcesAt) == FontStatus::kOk;
}

FontStatus BuiltinFace::Locate(core::ByteMap& partition, std::size_t index, FileChecks* checks, Location& location,
                               std::size_t imageLimit) noexcept {
  if (checks && checks->partition_ == &partition) {
    location = checks->directory_[index];
    return FontStatus::kOk;
  }
  // Never interpret the tail of an ordinary large raster image as a slot.
  const auto header = partition.Map(0, 16);
  if (header.empty()) {
    return FontStatus::kNoRoom;
  }
  const auto length = core::LoadLe32(header, 8);
  const bool valid = core::LoadLe32(header, 0) == 0x4E464E42U && length >= header.size() && length <= imageLimit;
  partition.Unmap(header);
  if (!valid) {
    return FontStatus::kBadImage;
  }
  // Check every span before trusting even the first one. Consecutive
  // records cannot alias the rasters, one another or the writable store.
  const auto directory = partition.Map(kImageLimit, kDirectoryBytes);
  if (directory.empty()) {
    return FontStatus::kNoRoom;
  }
  bool good = core::LoadLe32(directory, 0) == kMagic &&
              core::LoadLe32(directory, kDirectoryBytes - 4) == core::Crc32(directory.first(kDirectoryBytes - 4));
  std::array<Location, kFiles.size()> slots{};
  std::size_t next = kFirstPage;
  for (std::size_t i = 0; i < kFiles.size(); ++i) {
    const auto start = core::LoadLe16(directory, 4 + i * 4);
    const auto pages = core::LoadLe16(directory, 6 + i * 4);
    good = good && start == next && pages > 0 && pages <= kMaxPages;
    slots[i] = {start, pages};
    next += pages;
  }
  partition.Unmap(directory);
  if (!good || next > kStoreAt / kPageBytes) {
    return FontStatus::kBadImage;
  }
  if (checks) {
    checks->partition_ = &partition;
    checks->directory_ = slots;
    checks->entries_ = {};
  }
  location = slots[index];
  return FontStatus::kOk;
}

FontStatus BuiltinFace::OpenImpl(core::ByteMap& partition, FaceId id, FileChecks* checks,
                                 std::optional<std::uint32_t> expected) noexcept {
  Close();
  const auto found = std::ranges::find(kFiles, id);
  if (partition.Size() != kPartitionBytes || found == kFiles.end()) {
    return FontStatus::kBadImage;
  }
  const auto index = static_cast<std::size_t>(found - kFiles.begin());
  Location location{};
  const auto status = Locate(partition, index, checks, location);
  if (status != FontStatus::kOk) {
    return status;
  }
  const auto [first, count] = location;
  const auto offset = first * kPageBytes;
  const auto capacity = count * kPageBytes;
  slot_ = partition.Map(offset, expected ? kHeaderBytes : capacity);
  if (slot_.empty()) {
    return FontStatus::kNoRoom;
  }
  partition_ = &partition;
  const std::size_t fileBytes = core::LoadLe32(slot_, 8);
  const std::size_t planBytes = core::LoadLe32(slot_, 12);
  if (core::LoadLe32(slot_, 0) != kMagic || core::LoadLe32(slot_, 4) != index || fileBytes == 0 ||
      fileBytes > capacity - kHeaderBytes || planBytes == 0 || planBytes > capacity - kHeaderBytes - fileBytes) {
    Close();
    return FontStatus::kBadImage;
  }
  std::span<const std::uint8_t> file;
  std::span<const std::uint8_t> image;
  if (expected) {
    mappedPlan_ = partition.Map(offset + capacity - planBytes, planBytes);
    if (mappedPlan_.empty()) {
      Close();
      return FontStatus::kNoRoom;
    }
    image = mappedPlan_;
    checks_ = checks;
    index_ = index;
    page_ = first;
    fileBytes_ = fileBytes;
  } else {
    file = slot_.subspan(kHeaderBytes, fileBytes);
    image = slot_.last(planBytes);
    expected = checks ? checks->Checksum(partition, index, file) : core::Crc32(file);
  }
  // Always rebind and validate the plan at the new virtual address.
  if (!plan_.BindChecked(file, image, *expected) ||
      core::LoadLe32(slot_, 16) != core::Crc32(slot_.subspan(20, kMetricsBytes), plan_.Checksum())) {
    Close();
    return FontStatus::kBadImage;
  }
  return FontStatus::kOk;
}

LineMetrics BuiltinFace::Metrics(std::uint16_t pixels) const noexcept {
  if (slot_.empty() || pixels < kFirstSize || pixels > kLastSize) {
    return {};
  }
  const auto row = slot_.subspan(20 + kIndexBytes + (pixels - kFirstSize) * kRowBytes, kRowBytes);
  const auto signedAt = [&](std::size_t at) { return static_cast<std::int16_t>(core::LoadLe16(row, at)); };
  return {signedAt(0),
          signedAt(2),
          core::LoadLe16(row, 4),
          core::LoadLe16(row, 6),
          {signedAt(8), core::LoadLe16(row, 10), signedAt(12), core::LoadLe16(row, 14)}};
}

std::span<const std::uint8_t> BuiltinFace::BaseMetrics(std::uint16_t pixels, std::uint32_t glyph) const noexcept {
  if (slot_.empty() || pixels < kFirstSize || pixels > kLastSize) {
    return {};
  }
  // All sizes share the same sorted glyph numbers. The pack pads
  // unused entries with UINT32_MAX, outside the TrueType glyph range.
  if (glyph == UINT32_MAX) {
    return {};
  }
  std::size_t low = 0;
  std::size_t high = kBaseCount;
  while (low < high) {
    const auto mid = low + (high - low) / 2;
    const auto found = core::LoadLe32(slot_, 20 + mid * 4);
    if (glyph == found) {
      const auto start = 20 + kIndexBytes + (pixels - kFirstSize) * kRowBytes;
      return slot_.subspan(start + kLines + mid * kRecord, kRecord);
    }
    if (glyph < found) {
      high = mid;
    } else {
      low = mid + 1;
    }
  }
  return {};
}

void BuiltinFace::Close() noexcept {
  if (partition_) {
    plan_ = {};
    checks_ = nullptr;
    if (!mappedPlan_.empty()) {
      partition_->Unmap(mappedPlan_);
      mappedPlan_ = {};
    }
    partition_->Unmap(slot_);
    slot_ = {};
    partition_ = nullptr;
  }
}

}  // namespace bn::draw
