#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include "font/glyph_buffer.h"

// Aligns a glyph's vertical stems with the pixel grid before the glyph is
// rasterized.
//
// FreeType's light hinting, which the font builder rasterizes with
// (font/build.h), snaps an outline to the pixel grid vertically but not
// horizontally. So a vertical stem falls wherever its outline puts it, on a
// different fraction of a pixel in each letter, and the same stem comes out
// as different columns of ink in different letters: two full columns and a
// light gray in one, and a light gray, two full columns and a light gray in
// the next. On a panel that shows one bit per pixel, where a dark gray is
// black and a light gray is white, the same stem is two pixels wide in one
// letter and three in the next, sometimes within the same letter.
//
// So the code moves each stem horizontally until its left edge lies on a
// pixel boundary, and the stem keeps its width. The first stem from the left
// moves to one of the two pixel boundaries on either side of it. Each later
// stem moves to the whole number of pixels from the first stem that is
// nearest its original distance, rounding halves to the left, so the space
// between two stems of a letter stays within half a pixel of the font's. Of
// the two boundaries, the code picks the one whose largest stem move is no
// larger than the other's, then the one whose moves are smaller in total,
// then the left one. In a letter with one stem, the stem moves at most half
// a pixel; in a letter with several, each stem moves less than a pixel. A
// point between two stems moves in proportion to its position between them,
// and a point beyond the outermost stems moves as the nearest of them does.
// Every stem of a given width is then drawn the same way in every letter of
// a face.
//
// If the glyph's picture would then reach further past its advance width
// than it did, or further before the pen, into the space of the neighboring
// letter, the code shifts the whole glyph a pixel back, keeping every stem on
// a pixel boundary. If the picture would still do so, the code leaves the
// glyph as it was, with no stems aligned.
//
// The glyph's advance width stays the outline's. The code reports how far
// its sides moved, meaning the points left of its first stem and right of
// its last, and the fonts image stores the moves (draw/font.h). The pen step
// from one glyph to the next includes them (layout/face_measure.h), so that
// two letters are as far apart as the font places them, to the nearest
// pixel, and not off by the sum of their moves. (A font whose letters all
// have one width records no moves, so that it keeps that width and its
// columns line up: font/build.h.) The code leaves a glyph as it was if its
// sides would move further than a signed byte can hold.
//
// The code finds a stem by a straight vertical edge of the outline between
// two of its points, at least a sixth of an em long. The stem's other side
// is where a horizontal line through the middle of that edge next meets the
// outline, on the side where the ink is, at a curve or a straight edge, no
// more than a sixth of an em away. Stems that overlap horizontally count as
// one, and the code places the first one's left edge on a pixel boundary. A
// round or slanted stroke has no such edge, and a glyph with no stem does
// not move.
//
// The code computes everything in whole 64ths of a pixel, so that every
// compiler produces the same image.
//
// The code is written to cost little for each glyph, on a 32-bit processor
// too:
//
//   - It computes in 32-bit numbers, which is exact while every coordinate
//     of the outline is within kMostStemCoordinate. It leaves an outline with
//     a coordinate beyond that as it is, with no stems aligned. A glyph is
//     that large only at a size of thousands of pixels.
//   - It keeps its working memory between glyphs, in a StemWork.
//   - It looks for the outline's straight vertical edges first, and returns
//     at once for a glyph that has none, as most round and slanted letters
//     do.
//   - It cuts a curve into lines only where a horizontal line through a stem
//     can meet the curve. A curve whose control points all lie on one side of
//     the line cannot cross it, because every point that the curve is cut at
//     lies among its control points.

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

// The largest coordinate, either way, of an outline whose stems the code
// aligns, in 64ths of a pixel: 16,384 pixels.
inline constexpr std::int32_t kMostStemCoordinate = 1048576;

struct StemsLinedUp {
  bool overflowed = false;  // Caller storage ran out before any point moved.
  std::size_t stems = 0;    // Stems aligned, with stems that overlap horizontally counted once.
  bool moved = false;       // Whether any point was moved.
  // How far the points left of the first stem moved horizontally, and those
  // right of the last, in 64ths of a pixel: 0 where there are no stems.
  std::int8_t left = 0;
  std::int8_t right = 0;
};

// The working memory of LineUpStems(). One of these serves any number of
// glyphs, one at a time, and grows to what the largest of them needs.
struct StemWork {
  // A straight vertical edge of the outline.
  struct Edge {
    std::int32_t x = 0;
    std::int32_t bottom = 0;
    std::int32_t top = 0;
    bool up = false;  // Whether the outline goes up along it.
  };
  struct Stem {
    std::int32_t left = 0;
    std::int32_t right = 0;
    std::int32_t move = 0;
  };
  GlyphBuffer<Edge> edges;
  GlyphBuffer<std::int32_t> crossings;
  GlyphBuffer<Stem> stems;
  GlyphBuffer<Stem> merged;
  GlyphBuffer<std::int32_t> moves;
};

// Moves the x coordinates of the points of an outline at `size` pixels per
// em, whose contours end at the points that `contourEnds` lists in order,
// and whose advance width is `advance` (in 64ths). An outline whose contours
// do not match its points is left as it is, and has no stems. So is an
// outline with a coordinate beyond kMostStemCoordinate.
StemsLinedUp LineUpStems(std::span<OutlinePoint> points, std::span<const std::uint16_t> contourEnds, std::uint16_t size,
                         std::int32_t advance, StemWork& work);

}  // namespace bn::font_tool
