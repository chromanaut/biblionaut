#include "reader/shapes.h"

#include <cstdint>

namespace bn::reader {

void PlaceLineAcross(GlyphPanel& panel, std::int32_t top, std::int32_t thickness, std::uint8_t ink) noexcept {
  panel.PlaceInk({.left = 0, .top = top, .width = panel.PageWidth(), .height = thickness}, ink);
}

void PlaceOutline(GlyphPanel& panel, const GlyphPanel::Area& area, std::int32_t stroke, std::uint8_t ink) noexcept {
  const std::int32_t right = area.left + area.width;
  const std::int32_t bottom = area.top + area.height;
  panel.PlaceInk({.left = area.left, .top = area.top, .width = area.width, .height = stroke}, ink);
  panel.PlaceInk({.left = area.left, .top = bottom - stroke, .width = area.width, .height = stroke}, ink);
  panel.PlaceInk({.left = area.left, .top = area.top, .width = stroke, .height = area.height}, ink);
  panel.PlaceInk({.left = right - stroke, .top = area.top, .width = stroke, .height = area.height}, ink);
}

void PlaceMinus(GlyphPanel& panel, std::int32_t x, std::int32_t y, std::int32_t arm, std::int32_t half) noexcept {
  panel.PlaceInk({.left = x - arm, .top = y - half, .width = 2 * arm, .height = 2 * half});
}

void PlacePlus(GlyphPanel& panel, std::int32_t x, std::int32_t y, std::int32_t arm, std::int32_t half) noexcept {
  PlaceMinus(panel, x, y, arm, half);
  panel.PlaceInk({.left = x - half, .top = y - arm, .width = 2 * half, .height = 2 * arm});
}

}  // namespace bn::reader
