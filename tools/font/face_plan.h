#pragma once

#include <ft2build.h>  // IWYU pragma: keep (defines FT_FREETYPE_H)
#include FT_FREETYPE_H

#include <cstdint>
#include <span>
#include <utility>
#include <vector>

#include "font/kerning.h"
#include "font/ligatures.h"
#include "font/preset.h"

// The parts of the font builder shared by offline images and the host
// experiment that measures a new size without rasterizing its characters.
namespace bn::font_tool {

struct FacePlan {
  FontLigatures ligatures;
  std::vector<std::uint16_t> extra;  // Ligature glyphs with no character in the set.
  FontKerning kerning;               // Font units, including the extra glyphs.
};

// A character that the image draws with a glyph that no character maps to
// in the font, and that glyph.
using GlyphOf = std::pair<std::uint32_t, std::uint16_t>;

// Read the font's tables once for all sizes. The builder may include
// small capitals and old-style figures in the set of font glyphs.
FacePlan PlanFor(FT_Face face, const std::vector<CodePoints>& characters, std::span<const GlyphOf> forms = {});

// One regular or italic face, with one shared blank picture. The parallel list maps
// indices in the layout tables back to the font's own glyph numbers.
struct MeasuredFace {
  std::vector<std::uint8_t> tables;
  std::vector<std::uint32_t> fontGlyphs;
};

bool MeasureFace(FT_Face face, const FaceFile& file, const std::vector<CodePoints>& characters, const FacePlan& plan,
                 std::uint16_t size, MeasuredFace& result);

}  // namespace bn::font_tool
