#pragma once

#include <ft2build.h>  // IWYU pragma: keep (defines FT_FREETYPE_H)
#include FT_FREETYPE_H

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include "draw/face_plan.h"
#include "draw/font.h"
#include "draw/glyph_store.h"
#include "font/paragraph_trial.h"
#include "font/reader_measure.h"

namespace bn::font_tool {

// One immutable selection for runtime.epub. The worker can close FreeType
// between measuring the face and drawing a page. Only the glyph store has
// pictures. Never erase a group while the panel still uses the page.
class RuntimeFace {
 public:
  using Work = ReaderMeasure::Work;
  [[nodiscard]] bool Measure(FT_Face font, const draw::FacePlan& plan, Work& work) noexcept;
  std::span<const std::uint8_t> Tables() const noexcept { return std::span(tables_).first(length_); }
  std::size_t Count() const noexcept { return count_; }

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

  std::array<std::uint8_t, ReaderMeasure::kTableBytes> tables_{};
  std::array<std::uint32_t, kTrialGlyphs> numbers_{};
  std::array<std::span<const std::uint8_t>, kTrialGlyphs> pictures_{};
  std::array<bool, kTrialGlyphs> needed_{};
  draw::FontImage image_;
  std::uint32_t checksum_ = 0;
  std::size_t count_ = 0;
  std::size_t length_ = 0;
};

}  // namespace bn::font_tool
