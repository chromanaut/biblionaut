#pragma once

#include <cstdint>

// Converts colors and transparency to gray. The PNG, GIF, and SVG readers use
// GrayOf(), and a JPEG's luma has the same weights, so a color has the same
// gray in a drawing as in a photograph. The ditherer (draw/dither.h) later
// reduces the grays to the levels of the panel.

namespace bn::draw {

// Returns the gray that is as bright as a color, from black (0) to white (255):
// 0.299 of its red, 0.587 of its green, and 0.114 of its blue.
constexpr std::uint8_t GrayOf(std::uint8_t red, std::uint8_t green, std::uint8_t blue) noexcept {
  return static_cast<std::uint8_t>(((77U * red) + (150U * green) + (29U * blue) + 128U) >> 8U);
}

// Returns `gray` composited over white paper at opacity `alpha`, from 0
// (transparent) to 255 (opaque). Rounds to the nearest gray, and halves up.
constexpr std::uint8_t OverWhite(std::uint8_t gray, std::uint8_t alpha) noexcept {
  // Most pixels of most pictures are opaque or transparent.
  if (alpha == 255) {
    return gray;
  }
  if (alpha == 0) {
    return 255;
  }
  // (gray * alpha + 255 * (255 - alpha)) / 255, rounded. The shifts divide by
  // 255 exactly for every gray and alpha.
  const std::uint32_t mixed = (std::uint32_t{gray} * alpha) + (255U * (255U - alpha)) + 128U;
  return static_cast<std::uint8_t>((mixed + (mixed >> 8U)) >> 8U);
}

}  // namespace bn::draw
