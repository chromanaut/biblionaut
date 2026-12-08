#include "draw/dither.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>

namespace bn::draw {

bool Ditherer::Begin(std::size_t width, std::uint32_t levels, std::span<std::int16_t> errors) noexcept {
  width_ = 0;
  if (width == 0 || width > kMostWidth || levels < 2 || levels > kMostLevels || errors.size() < ErrorsFor(width)) {
    return false;
  }
  width_ = width;
  levels_ = levels;
  errors_ = errors.first(ErrorsFor(width));
  std::fill(errors_.begin(), errors_.end(), std::int16_t{0});
  // The levels' grays, evenly spaced from 0 to 255. Row() looks them up for
  // each pixel, because computing one takes a division.
  const std::uint32_t steps = levels - 1;
  for (std::uint32_t level = 0; level < levels; ++level) {
    grays_[level] = static_cast<std::uint8_t>(((level * 255) + (steps / 2)) / steps);
  }
  return true;
}

bool Ditherer::Row(std::span<std::uint8_t> row) noexcept {
  if (width_ == 0 || row.size() != width_) {
    return false;
  }
  // The ditherer stores the diffused error in sixteenths of a gray level, so
  // that the parts of an error add up to the whole.
  const std::span<std::int16_t> here = errors_.first(width_ + 2);
  const std::span<std::int16_t> below = errors_.subspan(width_ + 2, width_ + 2);
  const auto steps = static_cast<std::int32_t>(levels_ - 1);
  for (std::size_t x = 0; x < width_; ++x) {
    // Pixel x is at index x + 1 in each row of errors.
    const std::int32_t carried = here[x + 1];
    const std::uint8_t was = row[x];
    // A white or black pixel with no error diffused to it is already the
    // highest or the lowest level, and leaves no error to diffuse.
    if (carried == 0 && (was == 0 || was == 255)) {
      continue;
    }
    const std::int32_t wanted = (std::int32_t{was} * 16) + carried;
    // The level nearest to the target gray, clamped to black and white.
    const std::int32_t clamped = std::clamp<std::int32_t>(wanted, 0, 255 * 16);
    const std::int32_t level = ((clamped * steps) + (255 * 8)) / (255 * 16);
    const std::int32_t gray = grays_[static_cast<std::size_t>(level)];
    row[x] = static_cast<std::uint8_t>(gray);
    // The remaining error, for the pixels to the right and below, clamped to
    // a gray's range so that the diffused error cannot grow without bound.
    const std::int32_t left = std::clamp<std::int32_t>(wanted - (gray * 16), -255 * 16, 255 * 16);
    // The last part is what the other parts leave, so that rounding loses
    // nothing. No part can exceed a gray's worth, and a pixel receives parts
    // from at most four pixels, so the sums fit in 16 bits.
    const std::int32_t right = (left * 7) / 16;
    const std::int32_t belowLeft = (left * 3) / 16;
    const std::int32_t straightBelow = (left * 5) / 16;
    here[x + 2] = static_cast<std::int16_t>(here[x + 2] + right);
    below[x] = static_cast<std::int16_t>(below[x] + belowLeft);
    below[x + 1] = static_cast<std::int16_t>(below[x + 1] + straightBelow);
    below[x + 2] = static_cast<std::int16_t>(below[x + 2] + (left - right - belowLeft - straightBelow));
  }
  // The errors for the row below become the errors for the next row.
  std::copy(below.begin(), below.end(), here.begin());
  std::fill(below.begin(), below.end(), std::int16_t{0});
  return true;
}

}  // namespace bn::draw
