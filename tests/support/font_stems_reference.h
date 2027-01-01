#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <span>
#include <vector>

#include "fonts/stems.h"

// Aligns stems in a second, simpler way, for the tests to compare with
// LineUpStems(). The code follows the rules that fonts/stems.h states, and
// shares none of LineUpStems()'s code.
//
// It computes in 64-bit numbers, so no outline is too large for it. It cuts
// every curve of the outline into lines before it looks for a stem, and tests
// each of those lines against each horizontal line that it draws through a
// stem. It looks for stems in every outline, but LineUpStems() returns early
// for an outline with no straight vertical edge.

namespace bn::test {

namespace stems_reference {

using fonts::kLeastSideMove;
using fonts::kMostSideMove;
using fonts::OutlinePoint;
using fonts::PointKind;
using fonts::StemsLinedUp;

// The greatest horizontal distance between the two points of a vertical edge: a
// 32nd of a pixel.
inline constexpr std::int64_t kAcross = 2;

// The number of lines into which the code cuts a curve, to find where a
// horizontal line meets it.
inline constexpr std::int64_t kSteps = 8;

// The heights along an edge, in eighths of its height, at which the code draws
// a horizontal line to find the stem's other side: its middle, and a quarter of
// the way in from either end. An arm or a bar can join the stem at one of these
// heights (as in an E or an H), so the code uses the narrowest width that it
// finds.
inline constexpr std::array<std::int64_t, 3> kHeightsInEighths = {4, 2, 6};

struct Point64 {
  std::int64_t x = 0;
  std::int64_t y = 0;
};

// Returns `num` divided by `den`, rounded to the nearest whole number. Rounds
// halves away from zero, whatever the signs.
inline std::int64_t Nearest(std::int64_t num, std::int64_t den) {
  if (den < 0) {
    num = -num;
    den = -den;
  }
  return num >= 0 ? (num + (den / 2)) / den : -((-num + (den / 2)) / den);
}

inline Point64 Of(const OutlinePoint& point) { return {point.x, point.y}; }

inline Point64 Between(const OutlinePoint& a, const OutlinePoint& b) {
  return {Nearest(std::int64_t{a.x} + b.x, 2), Nearest(std::int64_t{a.y} + b.y, 2)};
}

inline void Quadratic(Point64 from, Point64 control, Point64 to, std::vector<Point64>& out) {
  constexpr std::int64_t kWhole = kSteps * kSteps;
  for (std::int64_t k = 1; k <= kSteps; ++k) {
    const std::int64_t a = (kSteps - k) * (kSteps - k);
    const std::int64_t b = 2 * k * (kSteps - k);
    const std::int64_t c = k * k;
    out.push_back({Nearest((a * from.x) + (b * control.x) + (c * to.x), kWhole),
                   Nearest((a * from.y) + (b * control.y) + (c * to.y), kWhole)});
  }
}

inline void Cubic(Point64 from, Point64 first, Point64 second, Point64 to, std::vector<Point64>& out) {
  constexpr std::int64_t kWhole = kSteps * kSteps * kSteps;
  for (std::int64_t k = 1; k <= kSteps; ++k) {
    const std::int64_t rest = kSteps - k;
    const std::int64_t a = rest * rest * rest;
    const std::int64_t b = 3 * k * rest * rest;
    const std::int64_t c = 3 * k * k * rest;
    const std::int64_t d = k * k * k;
    out.push_back({Nearest((a * from.x) + (b * first.x) + (c * second.x) + (d * to.x), kWhole),
                   Nearest((a * from.y) + (b * first.y) + (c * second.y) + (d * to.y), kWhole)});
  }
}

// Returns a contour as straight lines, with the last joined to the first and
// each curve cut into kSteps lines. Two consecutive quadratic control points
// imply a point on the outline halfway between them, as in TrueType.
inline std::vector<Point64> Flattened(std::span<const OutlinePoint> contour) {
  std::vector<Point64> out;
  const std::size_t count = contour.size();
  if (count == 0) {
    return out;
  }
  // Start at the first point on the outline. A contour of only quadratic
  // control points starts at the point between its last and its first.
  std::size_t onFirst = count;
  for (std::size_t i = 0; i < count; ++i) {
    if (contour[i].kind == PointKind::kOn) {
      onFirst = i;
      break;
    }
  }
  const bool onAny = onFirst < count;
  const Point64 begin = onAny ? Of(contour[onFirst]) : Between(contour[count - 1], contour[0]);
  const std::size_t after = onAny ? onFirst + 1 : 0;
  const std::size_t left = onAny ? count - 1 : count;
  const auto point = [&](std::size_t k) -> const OutlinePoint& { return contour[(after + k) % count]; };
  out.push_back(begin);
  Point64 pen = begin;
  std::size_t k = 0;
  while (k < left) {
    const OutlinePoint& here = point(k);
    if (here.kind == PointKind::kOn) {
      pen = Of(here);
      out.push_back(pen);
      ++k;
    } else if (here.kind == PointKind::kQuadratic) {
      Point64 to = begin;
      if (k + 1 < left && point(k + 1).kind == PointKind::kQuadratic) {
        to = Between(here, point(k + 1));
        ++k;
      } else if (k + 1 < left) {
        to = Of(point(k + 1));
        k += 2;
      } else {
        ++k;
      }
      Quadratic(pen, Of(here), to, out);
      pen = to;
    } else {
      const Point64 second = k + 1 < left ? Of(point(k + 1)) : begin;
      const Point64 to = k + 2 < left ? Of(point(k + 2)) : begin;
      Cubic(pen, Of(here), second, to, out);
      pen = to;
      k += 3;
    }
  }
  return out;
}

// Returns where the horizontal line at height `y` meets the lines of
// `contours`, in 64ths, from left to right. `y` is in 128ths of a pixel and
// odd, so that the line never passes through a point.
inline std::vector<std::int64_t> Crossings(const std::vector<std::vector<Point64>>& contours, std::int64_t y) {
  std::vector<std::int64_t> crossings;
  for (const std::vector<Point64>& contour : contours) {
    for (std::size_t i = 0; i < contour.size(); ++i) {
      const Point64 a = contour[i];
      const Point64 b = contour[(i + 1) % contour.size()];
      const std::int64_t ay = 2 * a.y;
      const std::int64_t by = 2 * b.y;
      if ((ay < y) == (by < y)) {
        continue;
      }
      crossings.push_back(a.x + Nearest((y - ay) * (b.x - a.x), by - ay));
    }
  }
  std::ranges::sort(crossings);
  return crossings;
}

// A straight vertical edge of the outline.
struct Edge {
  std::int64_t x = 0;
  std::int64_t bottom = 0;
  std::int64_t top = 0;
  bool inkRight = false;  // Whether the ink is to its right, as at a stem's left edge.
};

struct Stem {
  std::int64_t left = 0;
  std::int64_t right = 0;
  std::int64_t move = 0;
};

// Adds to `edges` the straight vertical edges of a contour that are at least
// `longest` long. An edge is a run of lines between points on the outline, each
// no more than kAcross wide, that all go up or all go down. `clockwise` means
// that the ink is to the right of the outline's direction, as in TrueType.
inline void EdgesOf(std::span<const OutlinePoint> contour, bool clockwise, std::int64_t longest,
                    std::vector<Edge>& edges) {
  const std::size_t count = contour.size();
  const auto vertical = [&](std::size_t i) {
    const OutlinePoint& a = contour[i % count];
    const OutlinePoint& b = contour[(i + 1) % count];
    return a.kind == PointKind::kOn && b.kind == PointKind::kOn && std::llabs(std::int64_t{b.x} - a.x) <= kAcross &&
           a.y != b.y;
  };
  // Start after a line that is not part of an edge, so that no edge wraps
  // around the contour's start. A contour of only vertical lines has no
  // usable edge.
  if (count < 2) {
    return;
  }
  std::size_t start = 0;
  bool found = false;
  for (std::size_t i = 0; i < count && !found; ++i) {
    if (!vertical(i)) {
      start = i + 1;
      found = true;
    }
  }
  if (!found) {
    return;
  }
  bool inRun = false;
  Edge run;
  bool runUp = false;
  const auto close = [&]() {
    if (inRun && run.top - run.bottom >= longest) {
      run.inkRight = runUp == clockwise;
      edges.push_back(run);
    }
    inRun = false;
  };
  for (std::size_t n = 0; n < count; ++n) {
    const std::size_t i = start + n;
    if (!vertical(i)) {
      close();
      continue;
    }
    const OutlinePoint& a = contour[i % count];
    const OutlinePoint& b = contour[(i + 1) % count];
    const bool up = b.y > a.y;
    if (inRun && (up != runUp || std::llabs(std::int64_t{a.x} - run.x) > kAcross)) {
      close();
    }
    if (!inRun) {
      inRun = true;
      runUp = up;
      run = Edge{.x = a.x, .bottom = std::min(a.y, b.y), .top = std::max(a.y, b.y), .inkRight = false};
    } else {
      run.bottom = std::min<std::int64_t>(run.bottom, std::min(a.y, b.y));
      run.top = std::max<std::int64_t>(run.top, std::max(a.y, b.y));
    }
  }
  close();
}

// Returns how far `x` is past the pixel boundary to its left, in 64ths.
inline std::int64_t PastAnEdge(std::int64_t x) { return ((x % 64) + 64) % 64; }

// The pixel columns that a bitmap of the points covers, when each point moves
// by its own move plus `shift`: the first column, and the column after the
// last. FreeType's bitmap of the points covers the same columns.
struct Span {
  std::int64_t left = 0;
  std::int64_t right = 0;
};

inline std::int64_t PixelFloor(std::int64_t x) { return x >= 0 ? x / 64 : -((-x + 63) / 64); }

inline Span SpanOf(std::span<const OutlinePoint> points, std::span<const std::int64_t> moves, std::int64_t shift) {
  std::int64_t least = std::numeric_limits<std::int64_t>::max();
  std::int64_t most = std::numeric_limits<std::int64_t>::min();
  for (std::size_t i = 0; i < points.size(); ++i) {
    const std::int64_t x = points[i].x + (moves.empty() ? 0 : moves[i] + shift);
    least = std::min(least, x);
    most = std::max(most, x);
  }
  return {.left = PixelFloor(least), .right = -PixelFloor(-most)};
}

// Moves the points as fonts/stems.h specifies for LineUpStems(), and returns
// the same result.
inline StemsLinedUp LineUpStemsReference(std::span<OutlinePoint> points, std::span<const std::uint16_t> contourEnds,
                                         std::uint16_t size, std::int32_t advance) {
  StemsLinedUp lined;
  if (size == 0 || points.empty() || contourEnds.empty() || std::size_t{contourEnds.back()} + 1 != points.size()) {
    return lined;
  }
  std::vector<std::span<const OutlinePoint>> contours;
  std::size_t first = 0;
  for (const std::uint16_t end : contourEnds) {
    if (end < first) {
      return lined;
    }
    contours.emplace_back(points.subspan(first, std::size_t{end} - first + 1));
    first = std::size_t{end} + 1;
  }

  // The outline's direction around its ink, from the sign of its area.
  std::vector<std::vector<Point64>> lines;
  std::int64_t area = 0;
  for (const std::span<const OutlinePoint> contour : contours) {
    lines.push_back(Flattened(contour));
    const std::vector<Point64>& line = lines.back();
    for (std::size_t i = 0; i < line.size(); ++i) {
      const Point64 a = line[i];
      const Point64 b = line[(i + 1) % line.size()];
      area += (a.x * b.y) - (b.x * a.y);
    }
  }
  if (area == 0) {
    return lined;
  }
  const bool clockwise = area < 0;

  const std::int64_t em = std::int64_t{64} * size;
  const std::int64_t longest = em / 6;
  const std::int64_t widest = em / 6;
  std::vector<Edge> edges;
  for (const std::span<const OutlinePoint> contour : contours) {
    EdgesOf(contour, clockwise, longest, edges);
  }

  std::vector<Stem> stems;
  for (const Edge& edge : edges) {
    std::int64_t width = std::numeric_limits<std::int64_t>::max();
    for (const std::int64_t eighths : kHeightsInEighths) {
      const std::int64_t y = (2 * edge.bottom) + Nearest(2 * (edge.top - edge.bottom) * eighths, 8);
      const std::vector<std::int64_t> crossings = Crossings(lines, y % 2 == 0 ? y + 1 : y);
      // The edge's own crossing, and the next crossing on the side of its ink.
      const auto own = std::ranges::min_element(
          crossings, [&](std::int64_t a, std::int64_t b) { return std::llabs(a - edge.x) < std::llabs(b - edge.x); });
      if (own == crossings.end() || std::llabs(*own - edge.x) > kAcross + 1) {
        continue;
      }
      if (edge.inkRight && own + 1 != crossings.end()) {
        width = std::min(width, *(own + 1) - edge.x);
      } else if (!edge.inkRight && own != crossings.begin()) {
        width = std::min(width, edge.x - *(own - 1));
      }
    }
    if (width <= 0 || width > widest) {
      continue;
    }
    const std::int64_t left = edge.inkRight ? edge.x : edge.x - width;
    stems.push_back({.left = left, .right = left + width, .move = 0});
  }
  if (stems.empty()) {
    return lined;
  }
  std::ranges::sort(stems, [](const Stem& a, const Stem& b) { return a.left < b.left; });
  std::vector<Stem> merged;
  for (const Stem& stem : stems) {
    if (!merged.empty() && stem.left <= merged.back().right) {
      merged.back().right = std::max(merged.back().right, stem.right);
    } else {
      merged.push_back(stem);
    }
  }
  // Move the first stem to a pixel boundary. Keep each later stem's distance
  // from the first, rounded to a whole number of pixels with halves rounded to
  // the left. The space between two stems of a letter is then within half a
  // pixel of the font's. If each stem moved to its own nearest boundary, the
  // space could differ by up to a pixel.
  //
  // The first stem has a boundary on either side. Pick the one for which the
  // largest move of any stem is smaller. If these are equal, pick the one for
  // which the total of the moves is smaller, and otherwise the left one.
  const std::int64_t firstLeft = merged.front().left;
  const auto moveOf = [firstLeft](const Stem& stem, std::int64_t base) {
    const std::int64_t from = stem.left - firstLeft;
    return base + (((from + 31) / 64) * 64) - from;
  };
  const std::int64_t past = PastAnEdge(firstLeft);
  std::int64_t bestMost = std::numeric_limits<std::int64_t>::max();
  std::int64_t bestAll = std::numeric_limits<std::int64_t>::max();
  for (const std::int64_t base : {-past, 64 - past}) {
    if (base == 64) {
      continue;  // The first stem is already on a boundary, so it stays.
    }
    std::int64_t most = 0;
    std::int64_t all = 0;
    for (const Stem& stem : merged) {
      most = std::max<std::int64_t>(most, std::llabs(moveOf(stem, base)));
      all += std::llabs(moveOf(stem, base));
    }
    if (most < bestMost || (most == bestMost && all < bestAll)) {
      bestMost = most;
      bestAll = all;
      for (Stem& stem : merged) {
        stem.move = moveOf(stem, base);
      }
    }
  }

  std::vector<std::int64_t> moves;
  moves.reserve(points.size());
  for (const OutlinePoint& point : points) {
    const std::int64_t x = point.x;
    std::int64_t move = merged.front().move;
    if (x >= merged.back().right) {
      move = merged.back().move;
    } else if (x > merged.front().left) {
      for (std::size_t k = 0; k < merged.size(); ++k) {
        if (x <= merged[k].right) {
          move = merged[k].move;
          break;
        }
        if (k + 1 < merged.size() && x < merged[k + 1].left) {
          const Stem& from = merged[k];
          const Stem& to = merged[k + 1];
          move = from.move + Nearest((to.move - from.move) * (x - from.right), to.left - from.right);
          break;
        }
      }
    }
    moves.push_back(move);
  }

  // The bitmap may extend no further past the advance width, or before the pen,
  // than it did. If it would, shift the glyph back a whole pixel, which keeps
  // every stem on a pixel boundary, or leave the glyph as it was.
  const Span before = SpanOf(points, {}, 0);
  const std::int64_t leftmost = std::min<std::int64_t>(before.left, 0);
  const std::int64_t rightmost = std::max(before.right, PixelFloor(advance));
  const auto inside = [&](std::int64_t shift) {
    const Span after = SpanOf(points, moves, shift);
    return after.left >= leftmost && after.right <= rightmost;
  };
  std::int64_t shift = 0;
  if (!inside(0)) {
    if (inside(-64)) {
      shift = -64;
    } else if (inside(64)) {
      shift = 64;
    } else {
      return lined;
    }
  }
  // How far the glyph's sides moved, which the pen step includes.
  const std::int64_t left = merged.front().move + shift;
  const std::int64_t right = merged.back().move + shift;
  if (left < kLeastSideMove || left > kMostSideMove || right < kLeastSideMove || right > kMostSideMove) {
    return lined;
  }
  lined.stems = merged.size();
  lined.left = static_cast<std::int8_t>(left);
  lined.right = static_cast<std::int8_t>(right);
  for (std::size_t i = 0; i < points.size(); ++i) {
    const std::int64_t move = moves[i] + shift;
    if (move != 0) {
      points[i].x = static_cast<std::int32_t>(points[i].x + move);
      lined.moved = true;
    }
  }
  return lined;
}

}  // namespace stems_reference

using stems_reference::LineUpStemsReference;

}  // namespace bn::test
