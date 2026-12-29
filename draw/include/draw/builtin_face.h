#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include "core/byte_map.h"
#include "draw/face_plan.h"
#include "draw/font.h"

namespace bn::draw {

// An optional extension to the fonts image. The first 11 MiB hold the
// installed rasters. Each reading face has ten 64 KiB pages for its file
// and plan. The last MiB belongs only to the writable glyph store.
class BuiltinFace {
 public:
  static constexpr std::size_t kMiB = std::size_t{1024} * 1024;
  static constexpr std::size_t kImageLimit = 11 * kMiB;
  static constexpr std::size_t kSlotBytes = std::size_t{10} * 65536;
  static constexpr std::size_t kStoreAt = 13 * kMiB;
  static constexpr std::size_t kPartitionBytes = kStoreAt + kMiB;
  static constexpr std::uint16_t kFirstSize = 18;
  static constexpr std::uint16_t kLastSize = 47;
  static constexpr std::size_t kRowBytes = 16;
  static constexpr std::size_t kMetricsBytes = (kLastSize - kFirstSize + 1) * kRowBytes;
  static constexpr std::size_t kHeaderBytes = 20 + kMetricsBytes;
  static constexpr std::uint32_t kMagic = 0x02464E42;  // BNF, version 2.
  static_assert(kImageLimit + 3 * kSlotBytes <= kStoreAt);

  BuiltinFace() noexcept = default;
  BuiltinFace(const BuiltinFace&) = delete;
  BuiltinFace& operator=(const BuiltinFace&) = delete;
  ~BuiltinFace() { Close(); }

  // The partition must remain available until Close. A new call releases
  // the old mapping even if the requested face cannot be opened.
  [[nodiscard]] bool Open(core::ByteMap& partition, FaceRole role) noexcept;
  void Close() noexcept;
  // Copies of the plan also borrow the mapping.
  LineMetrics Metrics(std::uint16_t pixels) const noexcept;
  const FacePlan& Plan() const noexcept { return plan_; }

 private:
  core::ByteMap* partition_ = nullptr;
  std::span<const std::uint8_t> slot_;
  FacePlan plan_;
};

}  // namespace bn::draw
