#pragma once

#include <cstdint>
#include <span>

// Draws the markers of list items for a face that has no glyphs for them: a
// disc, a circle, and a square. The result has the format of a glyph's bitmap
// (draw/font.h): rows from the top, and two bits per pixel, from 0 for paper to
// 3 for full ink.
//
// The disc and the circle are centered in the box, and as wide as its narrower
// side. Their edges are antialiased, with sixteen samples per pixel. The
// circle's ring is a fifth of the circle's width, rounded to a whole pixel, and
// at least one pixel. The square fills the box with full ink.

namespace bn::draw {

enum class MarkerShape : std::uint8_t { kDisc, kCircle, kSquare };

// Clears the first PictureBytes(width, height) bytes of `picture`, and draws
// `shape` there, `width` by `height` pixels. Returns false, and draws nothing,
// if the box is empty or `picture` is smaller than that.
[[nodiscard]] bool PaintMarker(MarkerShape shape, std::uint8_t width, std::uint8_t height,
                               std::span<std::uint8_t> picture) noexcept;

}  // namespace bn::draw
