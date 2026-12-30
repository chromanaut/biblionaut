#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "core/storage.h"
#include "draw/builtin_face.h"
#include "draw/glyph_store.h"

namespace bn::font_tool {

// Measurements in quarters of a pixel, pixels and 64ths of a pixel,
// as in the picture header. Spaces can have metrics without ink.
struct GlyphMetrics {
  std::uint16_t advance;
  std::uint8_t width;
  std::uint8_t height;
  std::int8_t left;
  std::int8_t top;
  std::int8_t leftMoved;
  std::int8_t rightMoved;
  bool operator==(const GlyphMetrics&) const = default;
};

// A short-lived view over cached glyph measurements. The
// caller owns the bytes, including the cursor and pending write flag.
// A fresh buffer must be zeroed. Never retain the view across import.
class MetricCache {
 public:
  static constexpr std::size_t kBytes = 2048;
  static constexpr std::size_t kWideBytes = 3072;
  // Keep the former entry limit as a control for the same page tour.
  enum class Policy : std::uint8_t { kOriginalLimit, kFifo, kSecondChance };
  static constexpr std::size_t kCapacity = 166;
  static constexpr std::size_t kWideCapacity = 251;
  // A nonzero body size groups all measurements for that setting,
  // including other families and CSS sizes. Zero shares one snapshot.
  explicit MetricCache(std::span<std::uint8_t> bytes, Policy policy = Policy::kFifo, std::uint16_t bodySize = 0,
                       draw::GlyphStore* pictures = nullptr) noexcept
      : bytes_(bytes), policy_(policy), bodySize_(bodySize), pictures_(pictures) {}

  // Borrow the current built-in mapping only for this request.
  void UseBase(const draw::BuiltinFace& face) noexcept { base_ = &face; }
  bool CanProbe() const noexcept { return base_ != nullptr || Count() != 0; }

  std::uint16_t BodySize() const noexcept { return bodySize_; }

  bool Available() const noexcept { return bytes_.size() == kBytes || bytes_.size() == kWideBytes; }
  bool Ready() const noexcept;
  bool NeedsLoad() const noexcept { return Available() && !Ready(); }
  void Clear() noexcept;
  bool Pending() const noexcept;
  std::size_t Count() const noexcept;
  bool Load(core::Storage& card, std::string_view path) noexcept;
  bool Save(core::Storage& card, std::string_view path) noexcept;

  bool Find(std::uint32_t font, std::uint32_t glyph, std::uint16_t size, GlyphMetrics& value) const noexcept;
  // Insert only after a miss. Skip glyph IDs above 65535 and sizes above 255 px.
  void Remember(std::uint32_t font, std::uint32_t glyph, std::uint16_t size, GlyphMetrics value) noexcept;

 private:
  bool FindRow(std::uint32_t font, std::uint32_t glyph, std::uint16_t size, GlyphMetrics& value) const noexcept;
  std::size_t Limit() const noexcept {
    if (policy_ == Policy::kOriginalLimit) {
      return 127;
    }
    return bytes_.size() == kWideBytes ? kWideCapacity : kCapacity;
  }
  std::uint8_t FontSlot(std::uint32_t font) const noexcept;
  std::size_t Victim() noexcept;

  std::span<std::uint8_t> bytes_;
  Policy policy_;
  std::uint16_t bodySize_;
  draw::GlyphStore* pictures_;
  const draw::BuiltinFace* base_ = nullptr;
};
}  // namespace bn::font_tool
