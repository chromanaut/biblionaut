#pragma once

#include <ft2build.h>  // IWYU pragma: keep (it defines FT_FREETYPE_H)
#include FT_FREETYPE_H

#include <cstdint>
#include <vector>

#include "font/stems.h"

// Draws one glyph of a font file as a fonts image holds it: FreeType's light
// hinting, which fits the outline to the pixel grid vertically, then the stem
// alignment, which fits it horizontally (font/stems.h), then FreeType's
// rasterizer, and the reduction of its 256 grays to the image's four levels
// of ink.
//
// The font builder draws every glyph of an image with this (font/build.h).
// It needs nothing else of the builder, so other code can draw a glyph
// exactly as an image holds it.

namespace bn::font_tool {

// One glyph, drawn.
struct Picture {
  std::uint16_t advance = 0;  // The outline's advance width, in quarters of a pixel.
  std::uint8_t width = 0;
  std::uint8_t height = 0;
  std::int8_t left = 0;
  std::int8_t top = 0;
  std::vector<std::uint8_t> bytes;  // Two bits for each pixel, as draw/font.h packs them.
  bool stemsLinedUp = false;        // Whether its outline had stems, aligned with the pixel grid (font/stems.h).
  std::int8_t leftMoved = 0;        // How far that moved its sides, in 64ths of a pixel.
  std::int8_t rightMoved = 0;
};

enum class DrawStatus : std::uint8_t {
  kDrawn,
  kNotLoaded,    // FreeType could not load the glyph.
  kNotRendered,  // FreeType could not render it.
  kNotGray,      // FreeType did not render it in grays, as for a bitmap font.
  kTooLarge,     // The picture does not fit a glyph's record at this size.
};

// The working memory of DrawGlyph(). One of these serves any number of
// glyphs, one at a time, and grows to what the largest of them needs.
struct GlyphWork {
  std::vector<OutlinePoint> points;
  StemWork stems;
};

// Rasterizes glyph `index` of `face`, whose size is already set, first
// aligning its stems with the pixel grid if `lineUpStems`.
DrawStatus DrawGlyph(FT_Face face, FT_UInt index, bool lineUpStems, Picture& picture, GlyphWork& work);

}  // namespace bn::font_tool
