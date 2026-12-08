#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include "draw/fixed.h"
#include "draw/svg_path.h"

// A glyph's outline, as a fonts image stores it (draw/font.h): the shape that a
// font draws a letter with, independent of size, for letters that the painter
// fills when they are needed, so that the image need not store them as pictures
// (draw/letter.h).
//
// An outline is its contours, each a closed sequence of points, as a font file
// has them. A point is either on the curve or a control point that a curve is
// pulled towards: one quadratic control point between two on-curve points makes
// a quadratic curve, and two cubic control points make a cubic curve. Two
// consecutive quadratic control points imply an on-curve point halfway between
// them that is not stored, as in TrueType fonts; a contour may begin with a
// quadratic control point. Coordinates are in the font's units, x to the right
// and y up from the baseline.
//
// The format. Numbers are integers, stored seven bits per byte from the lowest
// bits up, with the top bit set in every byte of a number except the last, and
// at most three bytes per number. A number that may be negative is folded
// first: a number n that is not negative becomes 2n, and a negative number n
// becomes 2(-n) - 1.
//
//   contours        how many contours there are
//   for each contour:
//     points        how many points it has
//     for each point:
//       across      how far right of the previous point it is, folded,
//                   times four, plus its kind in the low two bits: 0 on the
//                   curve, 1 a quadratic control point, 2 a cubic control
//                   point
//       up          how far above the previous point it is, folded
//
// The first point of the first contour is relative to (0, 0), and the first
// point of each later contour is relative to the last point of the contour
// before it. An empty outline has nothing to draw.
//
// The bytes are not trusted. OutlineReader rejects an outline that ends before
// its counts say it should, has a number of more than three bytes or a point of
// none of the three kinds, has more than kMostPoints points, or has cubic
// control points other than in pairs followed by an on-curve point (or the
// contour's end). It clamps each coordinate of a point that lies further than
// kMostUnit from (0, 0) in either direction to that limit.

namespace bn::draw {

// The bounding box of an outline's points, in units: every point lies from
// `left` to `right` horizontally and from `bottom` to `top` vertically. The
// points include the control points, which a curve does not go beyond.
struct OutlineBox {
  bool any = false;  // False for an outline with no points; the other members are then 0.
  std::int32_t left = 0;
  std::int32_t bottom = 0;
  std::int32_t right = 0;
  std::int32_t top = 0;
};

class OutlineReader {
 public:
  // The most points an outline may have, over all its contours.
  static constexpr std::uint32_t kMostPoints = 1024;
  // The furthest a point may be from (0, 0), either way.
  static constexpr std::int32_t kMostUnit = 32767;

  // Passes the outline to `sink`: for each contour that has points, its start,
  // its lines and curves, and its close. A unit is kFixedOne, and y goes up.
  // False if the bytes are not a valid outline; by then the sink may have
  // received part of one. It reads each byte at most twice, and makes no more
  // calls to the sink than the number of points plus twice the number of
  // contours.
  [[nodiscard]] static bool Tell(std::span<const std::uint8_t> outline, PathSink& sink) noexcept;

  // Computes the bounding box of the outline's points, and how many points it
  // has. False if the bytes end before their counts say they should, or hold
  // more points than an outline may have. It does not check whether the curves
  // are stored validly: Tell() checks that.
  [[nodiscard]] static bool Measure(std::span<const std::uint8_t> outline, OutlineBox& box,
                                    std::uint32_t& points) noexcept;
};

}  // namespace bn::draw
