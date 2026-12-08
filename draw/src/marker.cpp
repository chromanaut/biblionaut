#include "draw/marker.h"

#include <algorithm>
#include <cstddef>

#include "draw/font.h"

namespace bn::draw {

bool PaintMarker(MarkerShape shape, std::uint8_t width, std::uint8_t height, std::span<std::uint8_t> picture) noexcept {
  const std::size_t bytes = PictureBytes(width, height);
  if (width == 0 || height == 0 || picture.size() < bytes) {
    return false;
  }
  std::fill(picture.begin(), picture.begin() + static_cast<std::ptrdiff_t>(bytes), std::uint8_t{0});
  // The middle of the box and the ring's two radii, whose squares the test
  // below uses, are in eighths of a pixel, so that the sixteen points of a
  // pixel, a quarter of a pixel apart and an eighth of a pixel in from its
  // sides, have whole coordinates.
  const std::int32_t across = std::min(width, height);
  const std::int32_t middleX = 4 * std::int32_t{width};
  const std::int32_t middleY = 4 * std::int32_t{height};
  const std::int32_t outer = 4 * across;
  const std::int32_t ring = std::max<std::int32_t>(1, (across + 2) / 5);
  const std::int32_t inner = std::max<std::int32_t>(outer - (8 * ring), 0);
  const bool hollow = shape == MarkerShape::kCircle;
  for (std::int32_t y = 0; y < height; ++y) {
    for (std::int32_t x = 0; x < width; ++x) {
      std::uint32_t covered = 16;
      if (shape != MarkerShape::kSquare) {
        covered = 0;
        for (std::int32_t j = 0; j < 4; ++j) {
          for (std::int32_t i = 0; i < 4; ++i) {
            const std::int32_t dx = (8 * x) + (2 * i) + 1 - middleX;
            const std::int32_t dy = (8 * y) + (2 * j) + 1 - middleY;
            const std::int32_t distance = (dx * dx) + (dy * dy);
            if (distance <= outer * outer && (!hollow || distance > inner * inner)) {
              ++covered;
            }
          }
        }
      }
      const std::uint32_t ink = ((covered * 3U) + 8U) / 16U;
      const std::size_t bit = 2 * static_cast<std::size_t>((y * width) + x);
      picture[bit / 8] = static_cast<std::uint8_t>(picture[bit / 8] | (ink << (6U - (bit % 8))));
    }
  }
  return true;
}

}  // namespace bn::draw
