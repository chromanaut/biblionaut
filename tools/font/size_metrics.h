#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

#include "draw/face_plan.h"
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

  struct MappedKerning {
    std::span<const std::uint8_t> image;
    std::span<std::uint8_t> work;
  };

  // Keep the font and optional image readable and unchanged and the
  // separate workspace writable. Ranges increase without overlap.
  // The role must be serif or sans. A mapped face skips the font's
  // kerning lookups. The workspace bounds
  // both PrepareParagraph and Choose (draw::KerningTable::WorkBytes).
  [[nodiscard]] bool Open(std::span<const std::uint8_t> font, draw::FaceRole role, std::span<const CodePoints> ranges,
                          std::optional<MappedKerning> mapped = std::nullopt);
  // Build on the host after Open without a mapped image. Empty on failure.
  std::vector<std::uint8_t> KerningImage() const;
  // Build the complete read-only plan, including the kerning image.
  std::vector<std::uint8_t> PlanImage() const;
  // The bound plan determines coverage. Keep its font and image and
  // the separate writable workspace alive until the face closes.
  [[nodiscard]] bool OpenMapped(const draw::FacePlan& plan, draw::FaceRole role, std::span<std::uint8_t> work);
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
  // exclude borrowed data, spare capacity, scratch space, FreeType and the glyph store.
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
