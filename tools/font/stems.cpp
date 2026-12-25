#include "font/stems.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdlib>
#include <limits>

#include "font/glyph_buffer.h"

namespace bn::font_tool {

namespace {

// The two points of a vertical edge are at most this far apart
// horizontally: a 32nd of a pixel.
constexpr std::int32_t kAcross = 2;

// How many lines a curve is cut into, to find where a horizontal line
// meets it.
constexpr std::int32_t kSteps = 8;

// The heights along an edge, in eighths of its height, at which the code
// draws a horizontal line to find the stem's other side: its middle, and a
// quarter of the way in from either end. So an arm or a bar joined to the
// stem at one of them (an E's, an H's) is avoided at another. The stem is
// the narrowest found.
constexpr std::array<std::int32_t, 3> kHeightsInEighths = {4, 2, 6};

struct Point32 {
  std::int32_t x = 0;
  std::int32_t y = 0;
};

// `num` divided by `den`, rounded to the nearest whole number with halves
// rounded away from zero, whatever the signs.
constexpr std::int32_t Nearest(std::int32_t num, std::int32_t den) {
  if (den < 0) {
    num = -num;
    den = -den;
  }
  return num >= 0 ? (num + (den / 2)) / den : -((-num + (den / 2)) / den);
}

// The same for a number that 32 bits may not hold.
constexpr std::int64_t NearestWide(std::int64_t num, std::int64_t den) {
  if (den < 0) {
    num = -num;
    den = -den;
  }
  return num >= 0 ? (num + (den / 2)) / den : -((-num + (den / 2)) / den);
}

Point32 Of(const OutlinePoint& point) { return {.x = point.x, .y = point.y}; }

Point32 Between(const OutlinePoint& a, const OutlinePoint& b) {
  return {.x = Nearest(a.x + b.x, 2), .y = Nearest(a.y + b.y, 2)};
}

// The point where a quadratic curve is cut after `k` of its kSteps lines.
Point32 QuadraticAt(Point32 from, Point32 control, Point32 to, std::int32_t k) {
  constexpr std::int32_t kWhole = kSteps * kSteps;
  const std::int32_t a = (kSteps - k) * (kSteps - k);
  const std::int32_t b = 2 * k * (kSteps - k);
  const std::int32_t c = k * k;
  return {.x = Nearest((a * from.x) + (b * control.x) + (c * to.x), kWhole),
          .y = Nearest((a * from.y) + (b * control.y) + (c * to.y), kWhole)};
}

// The same for a cubic curve.
Point32 CubicAt(Point32 from, Point32 first, Point32 second, Point32 to, std::int32_t k) {
  constexpr std::int32_t kWhole = kSteps * kSteps * kSteps;
  const std::int32_t rest = kSteps - k;
  const std::int32_t a = rest * rest * rest;
  const std::int32_t b = 3 * k * rest * rest;
  const std::int32_t c = 3 * k * k * rest;
  const std::int32_t d = k * k * k;
  return {.x = Nearest((a * from.x) + (b * first.x) + (c * second.x) + (d * to.x), kWhole),
          .y = Nearest((a * from.y) + (b * first.y) + (c * second.y) + (d * to.y), kWhole)};
}

// Gives `visit` the pieces of a contour in order: its lines and its curves,
// and last the line that joins its end to its start. Two consecutive
// quadratic control points imply a point on the outline halfway between
// them, as in TrueType. A curve that the contour's end cuts short ends at
// the contour's start.
template <typename Visitor>
void Walk(std::span<const OutlinePoint> contour, Visitor& visit) {
  const std::size_t count = contour.size();
  if (count == 0) {
    return;
  }
  std::size_t onFirst = count;
  for (std::size_t i = 0; i < count; ++i) {
    if (contour[i].kind == PointKind::kOn) {
      onFirst = i;
      break;
    }
  }
  // Start at the first point on the outline, or, for a contour of only
  // quadratic control points, at the point between its last and its first.
  const bool onAny = onFirst < count;
  const Point32 begin = onAny ? Of(contour[onFirst]) : Between(contour[count - 1], contour[0]);
  const std::size_t after = onAny ? onFirst + 1 : 0;
  const std::size_t left = onAny ? count - 1 : count;
  const auto point = [&](std::size_t k) -> const OutlinePoint& {
    const std::size_t i = after + k;
    return contour[i >= count ? i - count : i];
  };
  Point32 pen = begin;
  std::size_t k = 0;
  while (k < left) {
    const OutlinePoint& here = point(k);
    if (here.kind == PointKind::kOn) {
      visit.Line(pen, Of(here));
      pen = Of(here);
      ++k;
    } else if (here.kind == PointKind::kQuadratic) {
      Point32 to = begin;
      if (k + 1 < left && point(k + 1).kind == PointKind::kQuadratic) {
        to = Between(here, point(k + 1));
        ++k;
      } else if (k + 1 < left) {
        to = Of(point(k + 1));
        k += 2;
      } else {
        ++k;
      }
      visit.Quadratic(pen, Of(here), to);
      pen = to;
    } else {
      const Point32 second = k + 1 < left ? Of(point(k + 1)) : begin;
      const Point32 to = k + 2 < left ? Of(point(k + 2)) : begin;
      visit.Cubic(pen, Of(here), second, to);
      pen = to;
      k += 3;
    }
  }
  visit.Line(pen, begin);
}

// Adds up twice the area inside a contour, with its sign, with each curve
// cut into kSteps lines.
struct Area {
  std::int64_t twice = 0;

  void Line(Point32 a, Point32 b) { twice += (std::int64_t{a.x} * b.y) - (std::int64_t{b.x} * a.y); }
  void Quadratic(Point32 from, Point32 control, Point32 to) {
    Point32 pen = from;
    for (std::int32_t k = 1; k <= kSteps; ++k) {
      const Point32 next = QuadraticAt(from, control, to, k);
      Line(pen, next);
      pen = next;
    }
  }
  void Cubic(Point32 from, Point32 first, Point32 second, Point32 to) {
    Point32 pen = from;
    for (std::int32_t k = 1; k <= kSteps; ++k) {
      const Point32 next = CubicAt(from, first, second, to, k);
      Line(pen, next);
      pen = next;
    }
  }
};

// Collects where the horizontal line at height `y` meets a contour, in
// 64ths, with each curve cut into kSteps lines. `y` is in 128ths of a pixel
// and odd, so that the line never passes through a point.
struct Crossings {
  std::int32_t y = 0;
  GlyphBuffer<std::int32_t>* found = nullptr;

  [[nodiscard]] bool Below(Point32 point) const { return 2 * point.y < y; }

  void Line(Point32 a, Point32 b) const {
    const std::int32_t ay = 2 * a.y;
    const std::int32_t by = 2 * b.y;
    if ((ay < y) == (by < y)) {
      return;
    }
    // The product may need more than 32 bits, but for a glyph at any size
    // that a preset may name it does not, and a 32-bit processor divides
    // 32-bit numbers far faster than 64-bit ones.
    constexpr std::int64_t kNarrow = 1073741824;
    const std::int64_t num = std::int64_t{y - ay} * (b.x - a.x);
    const std::int32_t along = num > -kNarrow && num < kNarrow ? Nearest(static_cast<std::int32_t>(num), by - ay)
                                                               : static_cast<std::int32_t>(NearestWide(num, by - ay));
    found->Append(a.x + along);
  }
  // A point that a curve is cut at is a weighted mean of its control points,
  // rounded, so it lies no higher than the highest of them and no lower than
  // the lowest. A curve whose control points are all on one side of the line
  // has no line that crosses it.
  void Quadratic(Point32 from, Point32 control, Point32 to) const {
    const bool below = Below(from);
    if (Below(control) == below && Below(to) == below) {
      return;
    }
    Point32 pen = from;
    for (std::int32_t k = 1; k <= kSteps; ++k) {
      const Point32 next = QuadraticAt(from, control, to, k);
      Line(pen, next);
      pen = next;
    }
  }
  void Cubic(Point32 from, Point32 first, Point32 second, Point32 to) const {
    const bool below = Below(from);
    if (Below(first) == below && Below(second) == below && Below(to) == below) {
      return;
    }
    Point32 pen = from;
    for (std::int32_t k = 1; k <= kSteps; ++k) {
      const Point32 next = CubicAt(from, first, second, to, k);
      Line(pen, next);
      pen = next;
    }
  }
};

// The straight vertical edges of a contour that are at least `longest` long:
// runs of lines between points on the outline, each no more than kAcross
// wide, all going the same direction. Each edge records the direction of the
// outline along it.
void EdgesOf(std::span<const OutlinePoint> contour, std::int32_t longest, GlyphBuffer<StemWork::Edge>& edges) {
  const std::size_t count = contour.size();
  if (count < 2) {
    return;
  }
  const auto at = [&](std::size_t i) -> const OutlinePoint& {
    while (i >= count) {
      i -= count;
    }
    return contour[i];
  };
  const auto vertical = [&](std::size_t i) {
    const OutlinePoint& a = at(i);
    const OutlinePoint& b = at(i + 1);
    return a.kind == PointKind::kOn && b.kind == PointKind::kOn && std::abs(b.x - a.x) <= kAcross && a.y != b.y;
  };
  // Start after a line that is not part of an edge, so that no edge wraps
  // around the contour's start. A contour of only vertical lines has no
  // usable edge.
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
  StemWork::Edge run;
  const auto close = [&]() {
    if (inRun && run.top - run.bottom >= longest) {
      edges.Append(run);
    }
    inRun = false;
  };
  for (std::size_t n = 0; n < count; ++n) {
    const std::size_t i = start + n;
    if (!vertical(i)) {
      close();
      continue;
    }
    const OutlinePoint& a = at(i);
    const OutlinePoint& b = at(i + 1);
    const bool up = b.y > a.y;
    if (inRun && (up != run.up || std::abs(a.x - run.x) > kAcross)) {
      close();
    }
    if (!inRun) {
      inRun = true;
      run = StemWork::Edge{.x = a.x, .bottom = std::min(a.y, b.y), .top = std::max(a.y, b.y), .up = up};
    } else {
      run.bottom = std::min(run.bottom, std::min(a.y, b.y));
      run.top = std::max(run.top, std::max(a.y, b.y));
    }
  }
  close();
}

// How far `x` is past the pixel boundary to its left, in 64ths.
std::int32_t PastAnEdge(std::int32_t x) { return ((x % 64) + 64) % 64; }

// The pixel that `x` is in: `x` divided by 64 and rounded down, for any `x`.
std::int32_t PixelFloor(std::int32_t x) { return (x / 64) - (x % 64 < 0 ? 1 : 0); }

struct Span {
  std::int32_t left = 0;
  std::int32_t right = 0;
};

// The pixel columns that a picture of the points spans, with each point
// moved by its move plus `shift`, or not moved if there are no moves: the
// first column and the column after the last, as FreeType's picture of them
// spans them.
Span SpanOf(std::span<const OutlinePoint> points, std::span<const std::int32_t> moves, std::int32_t shift) {
  std::int32_t least = std::numeric_limits<std::int32_t>::max();
  std::int32_t most = std::numeric_limits<std::int32_t>::min();
  for (std::size_t i = 0; i < points.size(); ++i) {
    const std::int32_t x = points[i].x + (moves.empty() ? 0 : moves[i] + shift);
    least = std::min(least, x);
    most = std::max(most, x);
  }
  return {.left = PixelFloor(least), .right = -PixelFloor(-most)};
}

// Calls `each` with every contour of the points, in order.
template <typename Each>
void ForEachContour(std::span<const OutlinePoint> points, std::span<const std::uint16_t> contourEnds,
                    const Each& each) {
  std::size_t first = 0;
  for (const std::uint16_t end : contourEnds) {
    each(points.subspan(first, std::size_t{end} - first + 1));
    first = std::size_t{end} + 1;
  }
}

}  // namespace

StemsLinedUp LineUpStems(std::span<OutlinePoint> points, std::span<const std::uint16_t> contourEnds, std::uint16_t size,
                         std::int32_t advance, StemWork& work) {
  StemsLinedUp lined;
  if (size == 0 || points.empty() || contourEnds.empty() || std::size_t{contourEnds.back()} + 1 != points.size()) {
    return lined;
  }
  std::size_t first = 0;
  for (const std::uint16_t end : contourEnds) {
    if (end < first) {
      return lined;
    }
    first = std::size_t{end} + 1;
  }
  // Within this bound, no step below overflows a 32-bit number.
  for (const OutlinePoint& point : points) {
    if (point.x < -kMostStemCoordinate || point.x > kMostStemCoordinate || point.y < -kMostStemCoordinate ||
        point.y > kMostStemCoordinate) {
      return lined;
    }
  }
  const std::span<const OutlinePoint> outline = points;

  const std::int32_t em = 64 * std::int32_t{size};
  const std::int32_t longest = em / 6;
  const std::int32_t widest = em / 6;
  work.edges.Clear();
  ForEachContour(outline, contourEnds,
                 [&](std::span<const OutlinePoint> contour) { EdgesOf(contour, longest, work.edges); });
  if (work.edges.Overflowed()) {
    return {.overflowed = true};
  }
  const auto edges = work.edges.Items();
  // A glyph with no straight vertical edge has no stem, and stays as it is:
  // most round and slanted letters end here.
  if (edges.empty()) {
    return lined;
  }

  // The outline's direction around its ink, from the sign of its area.
  Area area;
  ForEachContour(outline, contourEnds, [&](std::span<const OutlinePoint> contour) { Walk(contour, area); });
  if (area.twice == 0) {
    return lined;
  }
  const bool clockwise = area.twice < 0;

  work.stems.Clear();
  for (const StemWork::Edge& edge : edges) {
    const bool inkRight = edge.up == clockwise;
    std::int32_t width = std::numeric_limits<std::int32_t>::max();
    for (const std::int32_t eighths : kHeightsInEighths) {
      const std::int32_t y = (2 * edge.bottom) + Nearest(2 * (edge.top - edge.bottom) * eighths, 8);
      work.crossings.Clear();
      const Crossings line{.y = y % 2 == 0 ? y + 1 : y, .found = &work.crossings};
      ForEachContour(outline, contourEnds, [&](std::span<const OutlinePoint> contour) { Walk(contour, line); });
      if (work.crossings.Overflowed()) {
        return {.overflowed = true};
      }
      const auto crossings = work.crossings.Items();
      std::sort(crossings.begin(), crossings.end());
      // The edge's own crossing, and the next one on the side of its ink.
      const auto own = std::min_element(crossings.begin(), crossings.end(), [&](std::int32_t a, std::int32_t b) {
        return std::abs(a - edge.x) < std::abs(b - edge.x);
      });
      if (own == crossings.end() || std::abs(*own - edge.x) > kAcross + 1) {
        continue;
      }
      if (inkRight && own + 1 != crossings.end()) {
        width = std::min(width, *(own + 1) - edge.x);
      } else if (!inkRight && own != crossings.begin()) {
        width = std::min(width, edge.x - *(own - 1));
      }
    }
    if (width <= 0 || width > widest) {
      continue;
    }
    const std::int32_t left = inkRight ? edge.x : edge.x - width;
    work.stems.Append({.left = left, .right = left + width, .move = 0});
  }
  if (work.stems.Overflowed()) {
    return {.overflowed = true};
  }
  const auto stems = work.stems.Items();
  if (stems.empty()) {
    return lined;
  }
  std::sort(stems.begin(), stems.end(),
            [](const StemWork::Stem& a, const StemWork::Stem& b) { return a.left < b.left; });
  work.merged.Clear();
  for (const StemWork::Stem& stem : stems) {
    const auto merged = work.merged.Items();
    if (!merged.empty() && stem.left <= merged.back().right) {
      merged.back().right = std::max(merged.back().right, stem.right);
    } else {
      work.merged.Append(stem);
      if (work.merged.Overflowed()) {
        return {.overflowed = true};
      }
    }
  }
  const auto merged = work.merged.Items();
  // Move the first stem to a pixel boundary, and each later stem to the
  // whole number of pixels from the first that is nearest its distance from
  // it, rounding halves to the left. The space between two stems of a letter
  // is then within half a pixel of the font's, where moving each stem to its
  // own nearest boundary would keep it within a pixel. Of the two
  // boundaries on either side of the first stem, pick the one whose largest
  // stem move is no larger than the other's, then the one whose moves are
  // smaller in total, then the left one.
  const std::int32_t firstLeft = merged.front().left;
  const auto moveOf = [firstLeft](const StemWork::Stem& stem, std::int32_t base) {
    const std::int32_t from = stem.left - firstLeft;
    return base + (((from + 31) / 64) * 64) - from;
  };
  const std::int32_t past = PastAnEdge(firstLeft);
  std::int32_t bestMost = std::numeric_limits<std::int32_t>::max();
  std::int32_t bestAll = std::numeric_limits<std::int32_t>::max();
  for (const std::int32_t base : {-past, 64 - past}) {
    if (base == 64) {
      continue;  // The first stem is already on a boundary, so it stays.
    }
    std::int32_t most = 0;
    std::int32_t all = 0;
    for (const StemWork::Stem& stem : merged) {
      most = std::max(most, std::abs(moveOf(stem, base)));
      all += std::abs(moveOf(stem, base));
    }
    if (most < bestMost || (most == bestMost && all < bestAll)) {
      bestMost = most;
      bestAll = all;
      for (StemWork::Stem& stem : merged) {
        stem.move = moveOf(stem, base);
      }
    }
  }

  if (!work.moves.Resize(points.size())) {
    return {.overflowed = true};
  }
  const auto moves = work.moves.Items();
  std::size_t at = 0;
  for (const OutlinePoint& point : points) {
    const std::int32_t x = point.x;
    std::int32_t move = merged.front().move;
    if (x >= merged.back().right) {
      move = merged.back().move;
    } else if (x > merged.front().left) {
      for (std::size_t k = 0; k < merged.size(); ++k) {
        if (x <= merged[k].right) {
          move = merged[k].move;
          break;
        }
        if (k + 1 < merged.size() && x < merged[k + 1].left) {
          const StemWork::Stem& from = merged[k];
          const StemWork::Stem& to = merged[k + 1];
          move = from.move + Nearest((to.move - from.move) * (x - from.right), to.left - from.right);
          break;
        }
      }
    }
    moves[at++] = move;
  }

  // The picture may reach no further past the advance width, or before the
  // pen, than it did. Otherwise the glyph shifts a whole pixel back, with
  // every stem still on a pixel boundary, or stays as it was.
  const Span before = SpanOf(points, {}, 0);
  const std::int32_t leftmost = std::min<std::int32_t>(before.left, 0);
  const std::int32_t rightmost = std::max(before.right, PixelFloor(advance));
  const auto inside = [&](std::int32_t shift) {
    const Span after = SpanOf(points, moves, shift);
    return after.left >= leftmost && after.right <= rightmost;
  };
  std::int32_t shift = 0;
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
  const std::int32_t left = merged.front().move + shift;
  const std::int32_t right = merged.back().move + shift;
  if (left < kLeastSideMove || left > kMostSideMove || right < kLeastSideMove || right > kMostSideMove) {
    return lined;
  }
  lined.stems = merged.size();
  lined.left = static_cast<std::int8_t>(left);
  lined.right = static_cast<std::int8_t>(right);
  for (std::size_t i = 0; i < points.size(); ++i) {
    const std::int32_t move = moves[i] + shift;
    if (move != 0) {
      points[i].x += move;
      lined.moved = true;
    }
  }
  return lined;
}

}  // namespace bn::font_tool
