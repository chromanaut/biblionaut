#pragma once

#include <cstdint>

#include "ui/glyph_panel.h"

// The shapes in the parts of the reader's own pages (ui/page_parts.h), drawn as
// rectangles (GlyphPanel::PlaceInk()).

namespace bn::ui {

// Draws a line across the whole page, from `top` down.
void PlaceLineAcross(GlyphPanel& panel, std::int32_t top, std::int32_t thickness,
                     std::uint8_t ink = GlyphPanel::kBlack) noexcept;

// Draws the edges of `area`, `stroke` pixels thick, inside the area.
void PlaceOutline(GlyphPanel& panel, const GlyphPanel::Area& area, std::int32_t stroke,
                  std::uint8_t ink = GlyphPanel::kBlack) noexcept;

// Draw a minus or a plus centered at `x`, `y`. Its strokes are 2 * `arm` long
// and 2 * `half` thick. These signs are shapes because a fonts image may lack
// the characters.
void PlaceMinus(GlyphPanel& panel, std::int32_t x, std::int32_t y, std::int32_t arm, std::int32_t half) noexcept;
void PlacePlus(GlyphPanel& panel, std::int32_t x, std::int32_t y, std::int32_t arm, std::int32_t half) noexcept;

}  // namespace bn::ui
