// Packs rows of grays that have been dithered to the panel's levels, for the
// panel and for the picture cache, and unpacks rows of the cache.
//
// A pixel of such a row is the gray of one of a few levels, from 0 for black to
// 255 for white, and most of a page is white with some black. So each of these
// functions handles four or eight pixels at once, and skips groups that are all
// white or all black without examining each pixel. The result is the same as
// examining every pixel.

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

namespace bn::reader {

// The level of a pixel dithered to one of `top` + 1 levels, whose gray is that
// level's gray, from 0 for black to 255 for white.
constexpr unsigned LevelOf(std::uint8_t gray, unsigned top) noexcept { return ((gray * top) + 127U) / 255U; }

// A byte of a row stored at `bits` bits per pixel (1, 2, 4 or 8) whose pixels
// are all white: the level `top` in each of its positions.
constexpr std::uint8_t KeptWhite(unsigned bits, unsigned top) noexcept {
  unsigned byte = 0;
  for (unsigned place = 0; bits != 0 && place < 8; place += bits) {
    byte |= top << place;
  }
  return static_cast<std::uint8_t>(byte & 0xFFU);
}

// Writes `grays` to `bits` in black and white, a bit per pixel: set where the
// pixel is white, with the leftmost pixel in the top bit of the first byte,
// and the bits after the last pixel clear. `bits` has at least
// (grays.size() + 7) / 8 bytes; the function clears any bytes beyond those.
// Returns whether any pixel is neither white nor black.
bool PackWhite(std::span<const std::uint8_t> grays, std::span<std::uint8_t> bits) noexcept;

// Writes the levels of `grays`, each the gray of one of `top` + 1 levels, to
// `kept` at `bits` bits per pixel (1, 2, 4 or 8), with the leftmost pixel in
// the top bits of the first byte: a row as the picture cache stores it. `kept`
// has at least ((grays.size() * bits) + 7) / 8 bytes, and the function clears
// the bits after the last pixel.
void PackLevels(std::span<const std::uint8_t> grays, unsigned bits, unsigned top,
                std::span<std::uint8_t> kept) noexcept;

// Writes a row that the cache stored, `width` pixels of `bits` bits whose
// white is the level `top`, to `white` in black and white, as PackWhite()
// leaves a row: (width + 7) / 8 bytes. Returns whether any pixel is neither
// white nor black.
bool UnpackWhite(std::span<const std::uint8_t> kept, std::size_t width, unsigned bits, unsigned top,
                 std::span<std::uint8_t> white) noexcept;

}  // namespace bn::reader
