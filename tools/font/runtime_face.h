#pragma once

#include <ft2build.h>  // IWYU pragma: keep (defines FT_FREETYPE_H)
#include FT_FREETYPE_H

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

#include "draw/face_plan.h"
#include "draw/font.h"
#include "draw/glyph_store.h"
#include "font/paragraph_trial.h"
#include "font/reader_measure.h"
#include "layout/face_setting.h"

namespace bn::font_tool {

// One immutable selection at one size. The worker can close FreeType
// between measuring the face and drawing a page. Only the glyph store has
// pictures. Never erase a group while the panel still uses the page.
class RuntimeFace final : public layout::ParagraphFace {
 public:
  using Work = ReaderMeasure::Work;
  // The caller keeps the bound plan and table storage alive for this face.
  [[nodiscard]] bool Measure(FT_Face font, const draw::FacePlan& plan, Work& work, std::span<std::uint8_t> storage,
                             std::uint16_t pixels = kRuntimeSize) noexcept;
  std::span<const std::uint8_t> Tables() const noexcept { return tables_; }
  std::size_t Count() const noexcept { return count_; }

  // The single-size control substitutes its measured face only at 1 em.
  std::uint16_t SizeFor(std::uint16_t, std::uint16_t scale) const noexcept override {
    return scale == 1000 ? Size() : 0;
  }
  std::uint16_t Size() const noexcept { return count_ == 0 ? 0 : image_.FaceAt(0).Size(); }
  draw::Face For(std::string_view text, std::uint16_t pixels) const noexcept override;
  // Local glyph numbers and offsets can coincide with an installed face.
  std::optional<std::uint32_t> Handle(const draw::Glyph& glyph) const noexcept;

  // Start each resolution with Begin, then request each placed local
  // glyph index. Run Draw once if there are any misses.
  void Begin() noexcept;
  [[nodiscard]] bool Request(std::uint32_t index, draw::GlyphStore& store) noexcept;
  [[nodiscard]] bool Draw(FT_Face font, draw::GlyphStore& store, Work& work) noexcept;
  std::span<const std::uint8_t> PictureAt(std::uint32_t index) const noexcept {
    return index < count_ ? pictures_[index] : std::span<const std::uint8_t>{};
  }

  unsigned hits = 0;
  unsigned misses = 0;
  unsigned drawn = 0;

 private:
  draw::GlyphKey Key(std::size_t index) const noexcept;
  bool Find(std::size_t index, draw::GlyphStore& store) noexcept;

  // Bound the fixed Noto sample independently of a general paragraph.
  // Leave the handle stride at kTrialGlyphs for the existing page traces.
  static constexpr std::size_t kCapacity = 40;
  static_assert(kCapacity <= kTrialGlyphs);
  std::span<const std::uint8_t> tables_;
  std::array<std::uint32_t, kCapacity> indices_{};
  std::array<std::span<const std::uint8_t>, kCapacity> pictures_{};
  std::array<bool, kCapacity> needed_{};
  draw::FontImage image_;
  const draw::FacePlan* plan_ = nullptr;
  std::size_t count_ = 0;
};

// A page can refer to several measured sizes of one font. Each slot
// identifies an immutable (font, size) selection until the page retires.
// The caller owns the slots and shares a single Work across them.
class RuntimeSizes final : public layout::ParagraphFace {
 public:
  static constexpr std::size_t kThreeSizeBytes = 3584;
  // Pack the tables consecutively. If any size fails, discard the group
  // before attaching it to the viewer.
  [[nodiscard]] bool Measure(FT_Face font, const draw::FacePlan& plan, RuntimeFace::Work& work,
                             std::span<std::uint8_t> storage, std::span<const std::uint16_t> pixels) noexcept;
  explicit RuntimeSizes(std::span<RuntimeFace> faces) noexcept : faces_(faces) {}
  draw::Face For(std::string_view text, std::uint16_t pixels) const noexcept override;
  std::optional<std::uint32_t> Handle(const draw::Glyph& glyph) const noexcept;
  struct Counts {
    unsigned hits = 0;
    unsigned misses = 0;
    unsigned drawn = 0;
  };
  Counts Totals() const noexcept;
  void Begin() noexcept;
  [[nodiscard]] bool Draw(FT_Face font, draw::GlyphStore& store, RuntimeFace::Work& work) noexcept;
  [[nodiscard]] bool Request(std::uint32_t handle, draw::GlyphStore& store) noexcept;
  std::span<const std::uint8_t> PictureAt(std::uint32_t handle) const noexcept;

 private:
  std::span<RuntimeFace> faces_;
};

}  // namespace bn::font_tool
