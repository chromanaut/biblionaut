#pragma once

#include <ft2build.h>  // IWYU pragma: keep (defines FT_FREETYPE_H)
#include FT_FREETYPE_H

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "core/arena.h"
#include "draw/face_plan.h"
#include "draw/font.h"
#include "draw/kerning_table.h"
#include "font/glyph.h"
#include "font/kerning.h"
#include "font/ligatures.h"
#include "font/preset.h"
#include "font/size_metrics.h"

// The parts of the font builder shared by offline images and the host
// experiment that measures a new size without rasterizing its characters.
namespace bn::font_tool {

// The same glyph order and ligature limit as an offline face. Index zero
// is the missing glyph. Encoded characters begin at one and unencoded
// ligatures follow them. These tables are independent of size.
struct MeasurementPlan {
  std::vector<std::uint32_t> characters;
  std::vector<std::uint32_t> fontGlyphs;
  FaceLigatures ligatures;
  KerningIndex kerning;
  draw::KerningTable mapped;
  std::span<std::uint8_t> work;
  draw::FacePlan face;

  // Use the same full-face indices whether the host owns the tables or
  // borrows them. The latter path leaves the vectors empty.
  const draw::KerningTable& MappedKerning() const { return face.IsBound() ? face.Kerning() : mapped; }
  std::size_t Glyphs() const { return face.IsBound() ? face.Glyphs() : fontGlyphs.size(); }
  // Zero for characters outside the configured coverage.
  std::uint32_t Index(std::uint32_t code) const {
    if (face.IsBound()) {
      return face.Index(code);
    }
    const auto at = std::ranges::lower_bound(characters, code);
    return at == characters.end() || *at != code ? 0 : static_cast<std::uint32_t>(at - characters.begin() + 1);
  }
  std::uint32_t FontGlyph(std::uint32_t index) const {
    return face.IsBound() ? face.FontGlyph(index) : fontGlyphs[index];
  }
  std::uint32_t Character(std::uint32_t index) const {
    if (face.IsBound()) {
      return face.Character(index);
    }
    return index == 0 || index > characters.size() ? draw::FacePlan::kUnencoded : characters[index - 1];
  }
  std::size_t Ligatures() const { return face.IsBound() ? face.Ligatures() : ligatures.ligatures.size(); }
  FaceLigature LigatureAt(std::size_t index) const {
    return face.IsBound() ? face.LigatureAt(index) : ligatures.ligatures[index];
  }
};

enum class KerningSource : std::uint8_t { kFont, kMapped };
MeasurementPlan PlanMeasurements(FT_Face face, std::span<const CodePoints> ranges,
                                 KerningSource source = KerningSource::kFont);

struct MeasuredFace {
  std::vector<std::uint8_t> tables;
  std::size_t measured = 0;
  bool kerningFits = true;
};

// The selected indices are in the order of the new face. Its prefix is
// the previous face at this size, whose metrics can be copied verbatim.
// Keep kerningFits across extensions of that size: a font whose kerning may
// not fit at every size needs a count of the full set's classes, and this
// avoids counting them more than once.
bool MeasureFace(FT_Face face, const FaceFile& file, const MeasurementPlan& plan,
                 std::span<const std::uint32_t> selected, const draw::Face& previous, std::uint16_t size,
                 MeasuredFace& result);

// Build a single layout image directly in the caller's buffer. On a
// limit the old image is untouched. At the same size, reuse measurements
// by full plan index even when the new local order differs.
struct ParagraphFace {
  std::span<const std::uint32_t> selected;
  draw::Face previous;
  std::span<const std::uint32_t> previousIndices;
  std::span<std::uint8_t> tables;
  std::size_t measured = 0;
};
SizeMetrics::Preparation MeasureParagraph(FT_Face face, const FaceFile& file, const draw::FacePlan& plan,
                                          std::uint16_t size, core::Arena& scratch, GlyphWork& work,
                                          ParagraphFace& result);

}  // namespace bn::font_tool
