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
  // Glyph store keys use the font glyph number. Raise the version when
  // DrawGlyph changes its measurements or pixels. The built-in reader
  // uses a hint map. Standalone faces still align every glyph.
  static constexpr std::uint16_t kRules = 4;
  static constexpr std::uint16_t kUniformRules = 2;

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
  // The role must be serif, sans or mono. A mapped face skips the font's
  // kerning lookups. The workspace bounds
  // both PrepareParagraph and Choose (draw::KerningTable::WorkBytes).
  [[nodiscard]] bool Open(std::span<const std::uint8_t> font, draw::FaceRole role, std::span<const CodePoints> ranges,
                          std::optional<MappedKerning> mapped = std::nullopt, draw::LetterForms forms = {});
  // Build on the host after Open without a mapped image. Empty on failure.
  std::vector<std::uint8_t> KerningImage() const;
  // Build the complete read-only plan, including the kerning image.
  // A predicate selects characters whose glyphs may use light hinting.
  // Glyph zero and ligature outputs keep the same hinting as the base text.
  using HintCharacter = bool (*)(std::uint32_t);
  std::vector<std::uint8_t> PlanImage(HintCharacter hint = nullptr) const;
  // Separate writable buffers. Preparation borrows scratch for one call
  // and keeps the layout in tables. Keep both buffers, the font and the
  // plan image alive until the face closes.
  struct Workspace {
    std::span<std::uint8_t> scratch;
    std::span<std::uint8_t> tables;
  };
  [[nodiscard]] bool OpenMapped(const draw::FacePlan& plan, draw::FaceRole role, Workspace work);
  // Bytes used in scratch by the last mapped preparation.
  std::size_t ScratchBytes() const;
  [[nodiscard]] bool Choose(std::uint16_t size);
  // kNeedFont is specific to a probe without FreeType. A limit on
  // table bytes cannot be cured by reopening the same font.
  enum class Preparation : std::uint8_t { kReady, kLimit, kFailed, kNeedFont };
  // Replace only at a paragraph boundary after consuming all local
  // glyph indices. A successful replacement may renumber every glyph.
  enum class Coverage : std::uint8_t { kExtend, kReplace };
  // Single-style UTF-8 text. The limit includes previously measured glyphs
  // at the same size unless replacing. A limit on glyphs or workspace
  // leaves the old face and size intact. Fall back for the whole
  // paragraph if even a replacement returns kLimit.
  [[nodiscard]] Preparation PrepareParagraph(std::uint16_t size, std::string_view text, std::size_t limit,
                                             Coverage coverage = Coverage::kExtend);
  // Successful calls to MeasureGlyph during the last preparation.
  std::size_t LastMeasured() const;
  // For measuring paragraphs only. The glyphs have real bounds but all
  // reference one blank area. Use PictureFor after shaping each line.
  draw::Face Face() const;
  // File glyph number for the current local index, including unencoded
  // ligatures. Returns the missing glyph for an invalid index.
  std::uint32_t FontGlyph(std::uint32_t index) const;
  draw::FaceLines Lines() const;
  // PlanBytes counts only owned tables. TableBytes counts the layout
  // image and active indices, including a caller-supplied image. Neither
  // includes spare capacity, scratch space, FreeType or the glyph store.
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
