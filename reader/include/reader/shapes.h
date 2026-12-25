#pragma once

#include <cstdint>

#include "reader/glyph_panel.h"

// The shapes that the parts of the reader's own pages are made of
// (reader/page_parts.h), each placed in a glyph panel as rectangles of ink
// (GlyphPanel::PlaceInk()). They take every measure from their caller, which
// has it from the page's look (reader/page_look.h).

namespace bn::reader {

// A line across the whole page, `thickness` tall from `top` down.
void PlaceLineAcross(GlyphPanel& panel, std::int32_t top, std::int32_t thickness,
                     std::uint8_t ink = GlyphPanel::kBlack) noexcept;

// The edges of `area`, each `stroke` thick and inside it.
void PlaceOutline(GlyphPanel& panel, const GlyphPanel::Area& area, std::int32_t stroke,
                  std::uint8_t ink = GlyphPanel::kBlack) noexcept;

// A minus or a plus centered at `x` across and `y` down, which reaches `arm`
// from there each way in strokes twice `half` thick. They are shapes, and not
// characters, so that they do not depend on what the fonts image has.
void PlaceMinus(GlyphPanel& panel, std::int32_t x, std::int32_t y, std::int32_t arm, std::int32_t half) noexcept;
void PlacePlus(GlyphPanel& panel, std::int32_t x, std::int32_t y, std::int32_t arm, std::int32_t half) noexcept;

}  // namespace bn::reader
