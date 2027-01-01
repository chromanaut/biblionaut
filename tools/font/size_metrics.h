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
#include "fonts/measurement.h"

namespace bn::font_tool {

// Measures a font file at any size from kSmallestSize to kLargestSize, without
// drawing its glyphs, and makes a face for the layout code (docs/fonts.md). It
// runs on the host.
// bn-builtin-pack uses it to make the plans and the measurements of the
// built-in fonts.
//
// Call Open() or OpenMapped() first, and then Choose(), which measures every
// glyph, or PrepareParagraph(), which measures only the glyphs that a paragraph
// needs. Call Face() again after each of these calls. While the size stays the
// same, new glyphs are added after the earlier ones, whose indices do not
// change, unless you pass Coverage::kReplace.
//
// If Choose() returns false, or PrepareParagraph() returns kFailed, the object
// has no face until the next successful call.
class SizeMetrics {
 public:
  using Coverage = fonts::Coverage;
  using Preparation = fonts::Preparation;
  SizeMetrics();
  ~SizeMetrics();
  SizeMetrics(const SizeMetrics&) = delete;
  SizeMetrics& operator=(const SizeMetrics&) = delete;

  struct MappedKerning {
    std::span<const std::uint8_t> image;
    std::span<std::uint8_t> work;
  };

  // Opens a font for the characters in `ranges`, which must be in ascending
  // order without overlap. The role is serif, sans, monospace, or fallback.
  // `font`, and both spans of `mapped`, must outlast the face.
  //
  // `mapped` holds a buffer, and the result of an earlier KerningImage(), which
  // Open() uses in place of the font's own kerning. The size of the buffer
  // limits how many glyphs Choose() and PrepareParagraph() can measure
  // (draw::KerningTable::WorkBytes()).
  [[nodiscard]] bool Open(std::span<const std::uint8_t> font, draw::FaceRole role, std::span<const CodePoints> ranges,
                          std::optional<MappedKerning> mapped = std::nullopt, draw::LetterForms forms = {});
  // Returns the font's kerning for draw::KerningTable. Returns nothing if the
  // face was opened with a kerning image or a plan.
  std::vector<std::uint8_t> KerningImage() const;
  // Returns the complete plan for draw::FacePlan, including the kerning.
  // Returns nothing if KerningImage() does. `hint` selects the characters whose
  // glyphs get light hinting. The missing glyph always gets it, and a ligature
  // gets it if all of its letters do. Without `hint`, every glyph gets it.
  using HintCharacter = bool (*)(std::uint32_t);
  std::vector<std::uint8_t> PlanImage(HintCharacter hint = nullptr) const;
  // Two separate buffers. Each preparation uses `scratch` during the call, and
  // leaves the face in `tables`. Both buffers, the font, and the plan must
  // outlast the face.
  struct Workspace {
    std::span<std::uint8_t> scratch;
    std::span<std::uint8_t> tables;
  };
  [[nodiscard]] bool OpenMapped(const draw::FacePlan& plan, draw::FaceRole role, Workspace work);
  // The bytes of `scratch` that the last preparation used.
  std::size_t ScratchBytes() const;
  [[nodiscard]] bool Choose(std::uint16_t size);
  // Measures the glyphs that `text`, UTF-8 in one style, needs at `size`.
  // `limit` is for all glyphs of the face, including those from earlier calls
  // at the same size, unless `coverage` is kReplace.
  //
  // Returns kLimit if the glyphs exceed `limit` or do not fit in the buffers.
  // The face then stays as it was. Try again with kReplace, and if that also
  // returns kLimit, use another font for the whole paragraph.
  [[nodiscard]] Preparation PrepareParagraph(std::uint16_t size, std::string_view text, std::size_t limit,
                                             Coverage coverage = Coverage::kExtend);
  // The number of glyphs that the last preparation measured.
  std::size_t LastMeasured() const;
  // Returns the face, for layout only. Its glyphs have their real bounds, but
  // share one blank bitmap. PictureFor() returns the real bitmaps.
  draw::Face Face() const;
  // Returns the font's number for a glyph of Face(), or 0, the missing glyph,
  // if `index` is out of range.
  std::uint32_t FontGlyph(std::uint32_t index) const;
  draw::FaceLines Lines() const;
  // PlanBytes() counts the tables that this object owns for all sizes.
  // TableBytes() counts the tables of the current face, including those in a
  // caller's buffer. Neither counts spare capacity, `scratch`, FreeType, or the
  // glyph store.
  std::size_t PlanBytes() const;
  std::size_t TableBytes() const;

  enum class Result : std::uint8_t { kHit, kDrawn, kFailed };
  // Finds the bitmap of a glyph of Face() in `store`, or draws it and tries to
  // store it. `result` refers to memory of the store or of this object, and is
  // valid until the next call, a change of the size, or the erasure of a group
  // of the store.
  [[nodiscard]] Result PictureFor(std::uint32_t index, draw::GlyphStore& store, draw::StoredGlyph& result);

 private:
  struct Source;
  std::unique_ptr<Source> source_;
};

}  // namespace bn::font_tool
