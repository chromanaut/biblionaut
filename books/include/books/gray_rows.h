// Packs rows of a dithered picture for the panel and the picture cache. The
// ditherer writes each pixel as one byte, which holds the gray of one of a few
// levels, from 0 for black to 255 for white.
//
// Most pixels are white or black. If a packed byte holds four or eight pixels,
// PackLevels() therefore tests all of them together, and calculates the levels
// only if they are not all white or all black.

#pragma once

#include <cstdint>
#include <span>

namespace bn::reader {

// Returns the level, from 0 to `top`, that is nearest to `gray`.
constexpr unsigned LevelOf(std::uint8_t gray, unsigned top) noexcept { return ((gray * top) + 127U) / 255U; }

// Returns a byte of white pixels, at `bits` bits per pixel (1, 2, 4, or 8): the
// level `top` in each position.
constexpr std::uint8_t KeptWhite(unsigned bits, unsigned top) noexcept {
  unsigned byte = 0;
  for (unsigned place = 0; bits != 0 && place < 8; place += bits) {
    byte |= top << place;
  }
  return static_cast<std::uint8_t>(byte & 0xFFU);
}

// Writes the levels of the pixels in `grays` to `kept`, at `bits` bits per
// pixel (1, 2, 4, or 8), as the picture cache stores a row. The leftmost pixel
// is in the top bits of the first byte. `kept` needs ((grays.size() * bits) +
// 7) / 8 bytes: the function leaves out the pixels that do not fit, and clears
// the bits after the last pixel.
void PackLevels(std::span<const std::uint8_t> grays, unsigned bits, unsigned top,
                std::span<std::uint8_t> kept) noexcept;

}  // namespace bn::reader
