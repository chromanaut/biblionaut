#pragma once

#include <cstdint>
#include <span>

// The shapes drawn before a list item when the face has no glyph for them: a
// disc, a circle and a square, drawn in the format of a glyph's picture
// (draw/font.h): its rows from the top, two bits per pixel, 0 for paper and 3
// for full ink.
//
// A shape fills the box that the caller gives it. The disc and the circle are
// as wide as the box's narrower side, centered in the box, and their edges are
// antialiased: each pixel receives as much ink as the shape covers of it, to
// the nearest third, sampled at sixteen points of the pixel, four by four. The
// circle's ring is a fifth of the circle's width wide, to the nearest pixel,
// and at least one pixel. The square fills the whole box with full ink.
//
// A call examines each pixel of the box once, and sixteen points of each pixel.

namespace bn::draw {

enum class MarkerShape : std::uint8_t { kDisc, kCircle, kSquare };

// Draws `shape`, `width` by `height` pixels, into `picture`, after clearing its
// first PictureBytes(width, height) bytes. False, with nothing drawn, if the
// box is empty or `picture` is smaller than that.
[[nodiscard]] bool PaintMarker(MarkerShape shape, std::uint8_t width, std::uint8_t height,
                               std::span<std::uint8_t> picture) noexcept;

}  // namespace bn::draw
