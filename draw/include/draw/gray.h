#pragma once

#include <cstdint>

// How a color, and a color that is not fully opaque, become the gray in
// which a picture is drawn. Every kind of picture is converted to gray the
// same way, so that a color looks the same in a drawing as in a photograph.
// How many grays a panel can show is a separate matter, settled after this.

namespace bn::draw {

// A color as the gray it looks, from black (0) to white (255): 0.299 of its
// red, 0.587 of its green and 0.114 of its blue. These weights are how
// bright each color looks, and they define a JPEG's gray.
constexpr std::uint8_t GrayOf(std::uint8_t red, std::uint8_t green, std::uint8_t blue) noexcept {
  return static_cast<std::uint8_t>(((77U * red) + (150U * green) + (29U * blue) + 128U) >> 8U);
}

// `gray` at the opacity that `alpha` gives (255: fully opaque; 0: fully
// transparent), composited over white paper: how a pixel that the page
// shows through looks. Rounded to the nearest value, with halves rounded up.
constexpr std::uint8_t OverWhite(std::uint8_t gray, std::uint8_t alpha) noexcept {
  // (gray * alpha + 255 * (255 - alpha)) / 255, rounded. Dividing by 255
  // this way is exact for every value that the two can produce.
  const std::uint32_t mixed = (std::uint32_t{gray} * alpha) + (255U * (255U - alpha)) + 128U;
  return static_cast<std::uint8_t>((mixed + (mixed >> 8U)) >> 8U);
}

}  // namespace bn::draw
