#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string_view>

#include "draw/font.h"
#include "draw/glyph_store.h"
#include "font/preset.h"

namespace bn::font_tool {

// Host trial for one scalable reading face. The font bytes stay with the
// caller. A successful Open reads the font's features but prepares no size.
// Choose measures the entire set. PrepareParagraph measures just the
// additional glyphs a paragraph can use. Reacquire Face after either call.
// Within a size, expanding coverage preserves existing glyph indices. A Choose
// that returns false and a PrepareParagraph that returns kFailed leave no size.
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
  enum class Preparation : std::uint8_t { kReady, kLimit, kFailed };
  // Single-style UTF-8 text. The limit includes previously measured glyphs
  // at the same size. Exceeding it leaves the old face and size intact.
  [[nodiscard]] Preparation PrepareParagraph(std::uint16_t size, std::string_view text, std::size_t limit);
  // Successful calls to MeasureGlyph during the last preparation.
  std::size_t LastMeasured() const;
  // For measuring paragraphs only. The glyphs have real bounds but all
  // reference one blank area. Use PictureFor after shaping each line.
  draw::Face Face() const;
  draw::FaceLines Lines() const;
  // Payload bytes in the shared plan and in the current size. Both
  // exclude spare capacity, scratch space, FreeType and the glyph store.
  std::size_t PlanBytes() const;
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
