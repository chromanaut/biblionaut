#pragma once

#include <ft2build.h>  // IWYU pragma: keep (defines FT_FREETYPE_H)
#include FT_FREETYPE_H

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "draw/face_plan.h"
#include "draw/font.h"
#include "draw/kerning_table.h"
#include "font/kerning.h"
#include "font/ligatures.h"
#include "font/preset.h"

// Code that the font builder (font/build.h) shares with SizeMetrics
// (font/size_metrics.h), which measures a face at a new size without drawing
// its glyphs.
namespace bn::font_tool {

// A face's tables that do not depend on the size: its characters, the font's
// glyph numbers, its ligatures, and its kerning. Glyph 0 is the missing glyph.
// After it come the glyphs of the characters, and then the ligature glyphs that
// no requested character maps to. If `face` is bound, it supplies all of this,
// and the vectors are empty.
struct MeasurementPlan {
  std::vector<std::uint32_t> characters;
  std::vector<std::uint32_t> fontGlyphs;
  FaceLigatures ligatures;
  KerningIndex kerning;
  draw::KerningTable mapped;
  std::span<std::uint8_t> work;
  draw::FacePlan face;

  // The kerning table that the plan borrows, either from `face` or from a
  // separate image. Not open if the plan owns its kerning.
  const draw::KerningTable& MappedKerning() const { return face.IsBound() ? face.Kerning() : mapped; }
  std::size_t Glyphs() const { return face.IsBound() ? face.Glyphs() : fontGlyphs.size(); }
  // Returns 0 for a character that the face does not have.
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
                                 KerningSource source = KerningSource::kFont, draw::LetterForms forms = {});

struct MeasuredFace {
  std::vector<std::uint8_t> tables;
  std::size_t measured = 0;
  bool kerningFits = true;
};

// Measures the glyphs of a face at `size`, and writes the face's tables as an
// image with one face, for use in layout only. All of its glyphs share one
// blank bitmap. Returns false if FreeType cannot measure a glyph, or if the
// kerning does not fit `plan.work`.
//
// `selected` lists the glyphs of the new face by their indices in `plan`, and
// must begin with the missing glyph. If `previous` is valid, it must be the
// face that this function made at the same size for the first glyphs of
// `selected`, and `face` must still have that size. The function then copies
// their measurements. Also pass the earlier call's `kerningFits` in `result`,
// because the function counts the classes of the complete face only if
// `previous` is not valid.
bool MeasureFace(FT_Face face, const FaceFile& file, const MeasurementPlan& plan,
                 std::span<const std::uint32_t> selected, const draw::Face& previous, std::uint16_t size,
                 MeasuredFace& result);

}  // namespace bn::font_tool
