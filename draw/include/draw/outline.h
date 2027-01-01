#pragma once

#include <cstdint>
#include <span>

#include "draw/svg_path.h"

// The format of a glyph's outline in a fonts image (docs/fonts.md, Outlines,
// for letters larger than text). LetterPainter (draw/letter.h) draws from it.
//
// An outline consists of closed contours, and a contour of points. A point is
// on the curve, or is a quadratic or a cubic control point. As in TrueType, two
// consecutive quadratic control points imply a point on the curve halfway
// between them, and a contour may begin with a quadratic control point.
// Coordinates are in the font's units, with y up from the baseline.
//
//   contours        the number of contours
//   for each contour:
//     points        the number of its points
//     for each point:
//       across      the folded distance to the right of the previous point,
//                   times four, plus the kind of the point: 0 on the curve,
//                   1 a quadratic control point, 2 a cubic control point
//       up          the folded distance above the previous point
//
// A number has one to three bytes of seven bits each, the lowest bits first,
// with the top bit set in every byte except the last. Folding makes a distance
// positive: n becomes 2n, and -n becomes 2n - 1. The first point of the outline
// is relative to (0, 0), and the first point of each later contour is relative
// to the last point of the previous contour.

namespace bn::draw {

// The bounding box of an outline's points, in units. It includes the control
// points, so the curves are inside it too.
struct OutlineBox {
  bool any = false;  // Whether the outline has points. If not, the other members are 0.
  std::int32_t left = 0;
  std::int32_t bottom = 0;
  std::int32_t right = 0;
  std::int32_t top = 0;
};

// Reads outlines. Both functions accept any bytes, and treat an empty outline
// as a glyph with nothing to draw.
class OutlineReader {
 public:
  // The most points in all the contours of an outline.
  static constexpr std::uint32_t kMostPoints = 1024;
  // The limit of a coordinate, in units. The reader clamps coordinates to it.
  static constexpr std::int32_t kMostUnit = 32767;

  // Passes the lines and curves of each contour to `sink`, with kFixedOne for a
  // unit. Returns false if the bytes are not a valid outline, or have more than
  // kMostPoints points. The sink may have received a part of the outline by
  // then. Cubic control points are valid only in pairs. A pair must follow a
  // point on the curve, and precede another such point or end the contour.
  //
  // Tell() reads each byte at most twice, and calls the sink at most once for
  // each point and twice for each contour.
  [[nodiscard]] static bool Tell(std::span<const std::uint8_t> outline, PathSink& sink) noexcept;

  // Computes the bounding box and the number of the outline's points. Returns
  // false in the same cases as Tell(), except that it does not check the order
  // of the control points.
  [[nodiscard]] static bool Measure(std::span<const std::uint8_t> outline, OutlineBox& box,
                                    std::uint32_t& points) noexcept;
};

}  // namespace bn::draw
