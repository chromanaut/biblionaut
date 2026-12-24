#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>

#include "draw/font.h"
#include "draw/glyph_store.h"
#include "font/preset.h"

namespace bn::font_tool {

// Host trial for one scalable reading face. The font bytes stay with the
// caller. A successful Open reads the font's features but prepares no size.
// Choose measures the requested character ranges and their ligatures at
// one size, without drawing them. The size and its faces live until the
// next Open, change of size or destruction. A failed change leaves no size.
class SizeMetrics {
 public:
  SizeMetrics();
  ~SizeMetrics();
  SizeMetrics(const SizeMetrics&) = delete;
  SizeMetrics& operator=(const SizeMetrics&) = delete;

  // The bytes must stay readable and unchanged. Ranges are in increasing
  // order without overlap. Role is serif or sans.
  [[nodiscard]] bool Open(std::span<const std::uint8_t> font, draw::FaceRole role, std::span<const CodePoints> ranges);
  [[nodiscard]] bool Choose(std::uint16_t size);
  // For measuring paragraphs only. The glyphs have real bounds but all
  // reference one blank area. Use PictureFor after shaping each line.
  draw::Face Face() const;
  draw::FaceLines Lines() const;
  std::size_t TableBytes() const;

  enum class Result : std::uint8_t { kHit, kDrawn, kFailed };
  // Use the current face's glyph index, including for an unencoded ligature.
  // The result borrows either the store or a single scratch picture. Consume
  // it before another call, a size change, or erasing a store group.
  [[nodiscard]] Result PictureFor(std::uint32_t index, draw::GlyphStore& store, draw::StoredGlyph& result);

 private:
  struct Source;
  std::unique_ptr<Source> source_;
};

}  // namespace bn::font_tool
