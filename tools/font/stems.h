#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

// Lines a glyph's vertical stems up with the pixels, before it is drawn.
//
// FreeType's light hinting, which the font builder draws with (font/build.h),
// moves an outline up and down to the pixels and not across. So a vertical
// stem falls wherever its outline puts it, a different fraction of a pixel in
// each letter, and the same stem comes out as different columns of ink in
// different letters: two full columns and a light gray in one, a light gray,
// two full columns and a light gray in the next. On a panel that shows one
// bit, where a dark gray is black and a light gray white, the same stem is
// two pixels wide in one letter and three in the next, sometimes in the same
// letter.
//
// So each stem is moved across until its left edge is on the edge of a
// pixel, and it keeps its width. The first, from the left, goes to one of
// the two edges either side of it, and each after it to the whole number of
// pixels from the first nearest its own distance, a half going left: so the
// room between two stems of a letter is within half a pixel of the font's.
// Of the two edges, the one that moves no stem further than the other does
// is taken, then the one that moves them less in all, then the left; a
// letter of one stem moves it half a pixel at the most, and of more, a stem
// less than a pixel. A point between two stems is moved in proportion to
// where it is between them, and a point beyond the outermost stems as the
// nearest of them is. Every stem of a width is then drawn the same in every
// letter of a face.
//
// A glyph whose picture would then reach further past its advance than it
// did, or further before the pen, into the room of the letter beside it, is
// moved a whole pixel back, every stem still on a pixel's edge; one that
// would still is left as it was, and has no stems lined up.
//
// The glyph's advance is its outline's, as before. What its sides moved by,
// the points left of its first stem and right of its last, is said, and the
// fonts image keeps it (draw/font.h): the pen's step from one glyph to the
// next takes it in (layout/face_measure.h), so that two letters are as far
// apart as the font sets them, to the nearest pixel, and not as far as their
// moves add up to. (Not in a font whose letters are all one width, which
// keeps them so, its columns lined up: font/build.h.) A glyph whose sides would move further than a signed
// byte holds is left as it was.
//
// A stem is found by a straight vertical edge of the outline between two of
// its points, at least a sixth of the em long; the stem's other side is where
// a line across the outline through the middle of that edge next meets it,
// on the side the ink is, curve or straight edge, no more than a sixth of the
// em away. Stems that overlap across are taken as one, the first's left edge
// put on a pixel's. A round or slanting stroke has no such edge, and a glyph
// with no stem is not moved.
//
// Everything is worked out in whole 64ths of a pixel, so that an image comes
// out the same from every compiler.

namespace bn::font_tool {

// A point of an outline as FreeType loads it at a size: on the outline, or
// the control point of a quadratic curve (TrueType's) or of a cubic one.
enum class PointKind : std::uint8_t { kOn, kQuadratic, kCubic };

struct OutlinePoint {
  std::int32_t x = 0;  // In 64ths of a pixel, y up.
  std::int32_t y = 0;
  PointKind kind = PointKind::kOn;
};

// The most a glyph's side may move either way, in 64ths: what a signed byte
// holds.
inline constexpr std::int32_t kLeastSideMove = -128;
inline constexpr std::int32_t kMostSideMove = 127;

struct StemsLinedUp {
  std::size_t stems = 0;  // Stems lined up, those overlapping across counted once.
  bool moved = false;     // Whether any point was moved.
  // How far the points left of the first stem moved across, and those right
  // of the last, in 64ths of a pixel: 0 where there are no stems.
  std::int8_t left = 0;
  std::int8_t right = 0;
};

// Moves the x of the points of an outline of `size` pixels to the em, whose
// contours end at the points `contourEnds` give, in order, and which moves
// the pen `advance` (in 64ths). An outline whose contours do not fit its
// points is left as it is, and has no stems.
StemsLinedUp LineUpStems(std::span<OutlinePoint> points, std::span<const std::uint16_t> contourEnds, std::uint16_t size,
                         std::int32_t advance);

}  // namespace bn::font_tool
