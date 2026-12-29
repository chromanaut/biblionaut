#include "draw/builtin_face.h"

#include <utility>

#include "core/checksum.h"
#include "core/endian.h"

namespace bn::draw {

bool BuiltinFace::Open(core::ByteMap& partition, FaceRole role) noexcept {
  Close();
  if (partition.Size() != kPartitionBytes || role > FaceRole::kMono) {
    return false;
  }
  // Never interpret the tail of an ordinary large raster image as a slot.
  const auto header = partition.Map(0, 16);
  if (header.empty()) {
    return false;
  }
  const auto length = core::LoadLe32(header, 8);
  const bool valid = core::LoadLe32(header, 0) == 0x4E464E42U && length >= header.size() && length <= kImageLimit;
  partition.Unmap(header);
  if (!valid) {
    return false;
  }
  const auto index = std::to_underlying(role);
  const auto slot = partition.Map(kImageLimit + index * kSlotBytes, kSlotBytes);
  if (slot.empty()) {
    return false;
  }
  const std::size_t fileBytes = core::LoadLe32(slot, 8);
  const std::size_t planBytes = core::LoadLe32(slot, 12);
  const auto data = slot.subspan(kHeaderBytes);
  if (core::LoadLe32(slot, 0) != kMagic || core::LoadLe32(slot, 4) != index || fileBytes > data.size() ||
      planBytes > data.size() - fileBytes || !plan_.Bind(data.first(fileBytes), data.subspan(fileBytes, planBytes)) ||
      core::LoadLe32(slot, 16) != core::Crc32(slot.subspan(20, kMetricsBytes), plan_.Checksum())) {
    plan_ = {};
    partition.Unmap(slot);
    return false;
  }
  partition_ = &partition;
  slot_ = slot;
  return true;
}

LineMetrics BuiltinFace::Metrics(std::uint16_t pixels) const noexcept {
  if (slot_.empty() || pixels < kFirstSize || pixels > kLastSize) {
    return {};
  }
  const auto row = slot_.subspan(20 + (pixels - kFirstSize) * kRowBytes, kRowBytes);
  const auto signedAt = [&](std::size_t at) { return static_cast<std::int16_t>(core::LoadLe16(row, at)); };
  return {signedAt(0),
          signedAt(2),
          core::LoadLe16(row, 4),
          core::LoadLe16(row, 6),
          {signedAt(8), core::LoadLe16(row, 10), signedAt(12), core::LoadLe16(row, 14)}};
}

void BuiltinFace::Close() noexcept {
  if (partition_) {
    plan_ = {};
    partition_->Unmap(slot_);
    slot_ = {};
    partition_ = nullptr;
  }
}

}  // namespace bn::draw
