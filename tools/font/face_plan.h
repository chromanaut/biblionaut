#pragma once

#include <ft2build.h>  // IWYU pragma: keep (defines FT_FREETYPE_H)
#include FT_FREETYPE_H

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "draw/font.h"
#include "draw/kerning_table.h"
#include "font/kerning.h"
#include "font/ligatures.h"
#include "font/preset.h"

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

}  // namespace bn::font_tool
