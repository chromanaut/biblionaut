#pragma once

#include <cstdint>
#include <span>

// The shapes that stand before an item of a list where a face has no glyph
// for them: a disc, a circle and a square, drawn as a glyph's picture is
// (draw/font.h): its rows from the top, two bits a pixel, 0 paper and 3 full
// ink.
//
// A shape fills the box it is given. The disc and the circle are as wide as
// the box's narrower side, in its middle, and their edges are shaded: each
// pixel is inked as much as the shape covers of it, to the nearest third,
// found from sixteen points of it, four by four. The circle's ring is a
// fifth of its width wide, to the nearest pixel, and a pixel at the least.
// The square is the whole box, all ink.
//
// A call looks at each pixel of the box once, and at sixteen points of it.

namespace bn::draw {

enum class MarkerShape : std::uint8_t { kDisc, kCircle, kSquare };

// Draws `shape`, `width` by `height` pixels, into `picture`, whose first
// PictureBytes(width, height) are cleared first. False, and nothing drawn,
// if the box is empty or `picture` is smaller than that.
[[nodiscard]] bool PaintMarker(MarkerShape shape, std::uint8_t width, std::uint8_t height,
                               std::span<std::uint8_t> picture) noexcept;

}  // namespace bn::draw
