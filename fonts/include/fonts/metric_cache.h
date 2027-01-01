#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "core/storage.h"
#include "draw/builtin_face.h"
#include "draw/glyph_store.h"

namespace bn::fonts {

// A glyph's measurements, in the units of draw::StoredGlyph. A glyph without a
// bitmap, such as a space, has them too.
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

// Finds the measurements of glyphs without FreeType. It looks first in the
// built-in face (UseBase()), then in a snapshot of measurements that it can
// save on the card, and then in the glyph store. The snapshot is for glyphs
// that no page has drawn yet, which the store therefore lacks.
//
// This is a view of a buffer that the caller owns. The buffer holds all of the
// snapshot's state, including whether it needs saving. It must be kBytes or
// kWideBytes long, and the caller fills a new one with zeros. An import can
// overwrite the buffer, so create this view again for each request.
//
// The file on the card is disposable. Load() rejects a damaged file. After a
// failed Save(), Pending() returns false until the snapshot gets a new
// measurement. docs/fonts.md (Caches of glyphs and measurements) explains the
// order.
class MetricCache {
 public:
  static constexpr std::size_t kBytes = 2048;
  static constexpr std::size_t kWideBytes = 3072;
  // The choice of the measurement to replace in a full snapshot. kOriginalLimit
  // is kFifo with fewer entries, for comparisons.
  enum class Policy : std::uint8_t { kOriginalLimit, kFifo, kSecondChance };
  static constexpr std::size_t kCapacity = 165;
  static constexpr std::size_t kWideCapacity = 250;
  // Each body text size has a separate snapshot, which `bodySize` identifies.
  // The snapshot also holds the other sizes and the families that books use at
  // that body size. Zero means one snapshot for all body sizes.
  explicit MetricCache(std::span<std::uint8_t> bytes, Policy policy = Policy::kFifo, std::uint16_t bodySize = 0,
                       draw::GlyphStore* pictures = nullptr) noexcept
      : bytes_(bytes), policy_(policy), bodySize_(bodySize), pictures_(pictures) {}

  // Borrows an open built-in face, which must outlive this view.
  void UseBase(const draw::BuiltinFace& face) noexcept { base_ = &face; }
  // Returns whether Find() has a built-in face or a snapshot with measurements
  // to search.
  bool CanProbe() const noexcept { return base_ != nullptr || Count() != 0; }

  std::uint16_t BodySize() const noexcept { return bodySize_; }

  // Returns whether the buffer has a valid size. Ready() also requires that it
  // holds a snapshot for this body size.
  bool Available() const noexcept { return bytes_.size() == kBytes || bytes_.size() == kWideBytes; }
  bool Ready() const noexcept;
  bool NeedsLoad() const noexcept { return Available() && !Ready(); }
  // Starts an empty snapshot.
  void Clear() noexcept;
  // Returns whether the snapshot has measurements that Save() has not written.
  bool Pending() const noexcept;
  std::size_t Count() const noexcept;
  // Reads the snapshot from the card. Starts an empty one, and returns false,
  // if the file is missing or invalid.
  bool Load(core::Storage& card, std::string_view path) noexcept;
  bool Save(core::Storage& card, std::string_view path) noexcept;

  bool Find(std::uint32_t font, std::uint32_t glyph, std::uint16_t size, GlyphMetrics& value) const noexcept;
  // Adds a measurement to the snapshot. Call this only after Find() fails.
  // Ignores a glyph number above 65,535 and a size above 255 pixels.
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
}  // namespace bn::fonts
