#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include "draw/fixed.h"
#include "draw/svg_path.h"

// A glyph's outline, as a fonts image keeps one (draw/font.h): the shape a
// font draws a letter with, at no size, for letters that are filled when
// they are wanted and not kept as pictures (draw/letter.h).
//
// An outline is its contours, each a closed run of points, as a font file
// has them. A point is on the outline, or it is one that a curve is pulled
// towards: one such point between two on the outline makes a curve of the
// second degree, and two of the other kind make one of the third. Two
// points of the first kind of curve that follow one another have a point
// on the outline half way between them that is not written, which is how a
// TrueType font writes its curves; a contour may begin with such a point.
// Coordinates are in the font's units, x to the right and y up from the
// baseline.
//
// How one is written. Numbers are whole, written seven bits to a byte from
// the lowest, every byte but the last of a number with its top bit set,
// three bytes to a number at the most. A number that may be less than
// nothing is folded first: twice itself if it is not, and one less than
// twice what it lacks of nothing if it is.
//
//   contours        how many contours there are
//   for each contour:
//     points        how many points it has
//     for each point:
//       across      how far to the right of the point before it is, folded,
//                   times four, and in the low two bits what it is: 0 on
//                   the outline, 1 pulling a curve of the second degree, 2
//                   one of the third
//       up          how far above the point before it is, folded
//
// The first point of the first contour is counted from (0, 0), and the
// first of each contour after it from the last point of the one before.
// An outline of no bytes is one with nothing to draw.
//
// The bytes are not trusted. An outline that ends before it says, has a
// number of more than three bytes or a point that is none of the three
// kinds, has more points than kMostPoints, or has the points of a curve of
// the third degree other than two together with a point on the outline (or
// the contour's end) after them, is refused. A point further from (0, 0)
// than kMostUnit either way is held there.

namespace bn::draw {

// The box round an outline's points, in units: every point of it is from
// `left` to `right` across and from `bottom` to `top` up, the points curves
// are pulled towards among them, which a curve does not go beyond.
struct OutlineBox {
  bool any = false;  // False for an outline with no points, and the rest are then nothing.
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

  // Tells `sink` the outline: for each contour that has points, where it
  // begins, its lines and curves, and that it closes. A unit is kFixedOne,
  // and y goes up. False if the bytes are not an outline; the sink may by
  // then have been told part of one. It looks at each byte twice at the
  // most, and tells the sink no more things than there are points and
  // twice the contours.
  [[nodiscard]] static bool Tell(std::span<const std::uint8_t> outline, PathSink& sink) noexcept;

  // The box round the outline's points, and how many points it has. False
  // if the bytes end before they say, or have more points than may be:
  // whether its curves are written as they may be is found in telling it.
  [[nodiscard]] static bool Measure(std::span<const std::uint8_t> outline, OutlineBox& box,
                                    std::uint32_t& points) noexcept;
};

}  // namespace bn::draw
