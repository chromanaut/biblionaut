#include "draw/flatten.h"

#include <algorithm>
#include <bit>
#include <cstddef>
#include <span>
#include <tuple>

namespace bn::draw {

namespace {

// How many times the flattener may halve a curve, which bounds the number of
// line segments the curve can become.
constexpr std::uint8_t kDeepest = 10;
static_assert(PathFlattener::kMostLinesPerCurve == 1U << kDeepest);
// And an arc becomes at most thirty-two curves: a whole turn, in pieces of a
// thirty-second of a turn.
static_assert(PathFlattener::kMostLinesPerArc == 32 * PathFlattener::kMostLinesPerCurve);

// One, as the square of a Unit.
constexpr std::uint64_t kUnitSquared = 1152921504606846976;

std::int64_t Size(std::int64_t value) noexcept { return value < 0 ? -value : value; }

Point Middle(Point a, Point b) noexcept {
  return {.x = static_cast<Fixed>(ShiftDown(std::int64_t{a.x} + b.x, 1)),
          .y = static_cast<Fixed>(ShiftDown(std::int64_t{a.y} + b.y, 1))};
}

// Whether a curve stays within the tolerance of the straight line between its
// ends. A curve is never further from that line than a quarter of how far its
// control points lie from where a straight line would have them: the offsets
// are (x1, y1) for one control point and (x2, y2) for the other. The test
// uses the larger horizontal and the larger vertical offset of the two, so
// that it errs towards dividing. `flatness` is sixteen times the tolerance
// squared.
bool Within(std::int64_t x1, std::int64_t y1, std::int64_t x2, std::int64_t y2, std::uint64_t flatness) noexcept {
  // Beyond this, the squares would not fit, and no curve with offsets this
  // large is flat.
  constexpr std::int64_t kTooFar = 1073741824;
  const std::int64_t across = std::max(Size(x1), Size(x2));
  const std::int64_t down = std::max(Size(y1), Size(y2));
  if (across >= kTooFar || down >= kTooFar) {
    return false;
  }
  return static_cast<std::uint64_t>((across * across) + (down * down)) <= flatness;
}

// Two numbers scaled to a size at which their squares can be added together:
// their true values are these times two to the power of `shift`.
struct Fitted {
  std::int64_t x = 0;
  std::int64_t y = 0;
  int shift = 0;
};

Fitted Fit(std::int64_t x, std::int64_t y) noexcept {
  const auto larger = static_cast<std::uint64_t>(std::max(Size(x), Size(y)));
  if (larger == 0) {
    return {};
  }
  // Fit the larger magnitude to 29 bits, leaving room to square both
  // components and add the results.
  const int shift = static_cast<int>(std::bit_width(larger)) - 29;
  if (shift > 0) {
    return {.x = ShiftDown(x, shift), .y = ShiftDown(y, shift), .shift = shift};
  }
  const auto factor = 1U << static_cast<unsigned>(-shift);
  return {.x = x * factor, .y = y * factor, .shift = shift};
}

// The flattener places an arc's ends on its ellipse from half the vector
// between them, which it keeps this many bits finer than a Fixed. On a long
// thin ellipse, the rounding error across the short axis is multiplied by the
// ratio of the long axis to the short one: a thousand times, on some ellipses.
constexpr int kFiner = 16;

// `fine`, which is kFiner bits finer than a Fixed, divided by `radius`, as a
// Unit; or as near to that as a Unit can hold where the radius is negligible
// beside `fine`.
std::int64_t InRadii(std::int64_t fine, std::int64_t radius) noexcept {
  constexpr std::uint64_t kFarOff = 2305843009213693952;
  constexpr std::uint64_t kFinerOne = 65536;
  // Shift the two down together until both are under 2^31, which keeps their
  // ratio and leaves room to multiply by kUnitOne.
  auto over = static_cast<std::uint64_t>(Size(fine));
  std::uint64_t under = static_cast<std::uint64_t>(radius) * kFinerOne;
  const int width = static_cast<int>(std::bit_width(over | under));
  if (width > 31) {
    const auto shift = static_cast<unsigned>(width - 31);
    over >>= shift;
    under >>= shift;
  }
  const auto ratio =
      static_cast<std::int64_t>(under == 0 ? kFarOff : (over * static_cast<std::uint64_t>(kUnitOne)) / under);
  return fine < 0 ? -ratio : ratio;
}

// `radius` multiplied by `length` times two to the power of `shift`, which is a
// Unit: a radius lengthened until it is long enough to reach the arc's end.
std::int64_t Lengthened(std::int64_t radius, std::int64_t length, int shift, bool& clamped) noexcept {
  const std::uint64_t product = static_cast<std::uint64_t>(radius) * static_cast<std::uint64_t>(length);
  const int down = kUnitBits - shift;
  const auto largest = static_cast<std::uint64_t>(kFixedMax);
  std::uint64_t longer = largest + 1;
  if (down >= 0) {
    longer = product >> static_cast<unsigned>(std::min(down, 63));
  } else if (-down < 32 && product <= (largest >> static_cast<unsigned>(-down))) {
    longer = product << static_cast<unsigned>(-down);
  }
  if (longer > largest) {
    clamped = true;
    return kFixedMax;
  }
  // Rounding must not leave it shorter than it was.
  return std::max(radius, static_cast<std::int64_t>(longer));
}

// A product of a number and a Unit, with the Unit's fraction shifted off again.
std::int64_t InUnits(std::int64_t product) noexcept { return ShiftDown(product, kUnitBits); }

// An ellipse, on which the flattener places the pieces of an arc.
struct Ellipse {
  std::int64_t radiusX = 0;
  std::int64_t radiusY = 0;
  SinCos axes;  // How far its axes are rotated.
  // The midpoint of the line between the arc's two ends, and the ellipse's
  // center relative to that midpoint: the first as a Fixed, the second on the
  // circle of radius one that the ellipse is stretched from.
  std::int64_t middleX = 0;
  std::int64_t middleY = 0;
  std::int64_t offsetX = 0;
  std::int64_t offsetY = 0;

  // The point on the ellipse that a point of that circle maps to.
  Point At(std::int64_t x, std::int64_t y, bool& clamped) const noexcept {
    const std::int64_t alongX = ShiftDown(radiusX * (x + offsetX), kUnitBits);
    const std::int64_t alongY = ShiftDown(radiusY * (y + offsetY), kUnitBits);
    return {.x = Clamp32(middleX + InUnits(axes.cos * alongX) - InUnits(axes.sin * alongY), clamped),
            .y = Clamp32(middleY + InUnits(axes.sin * alongX) + InUnits(axes.cos * alongY), clamped)};
  }
};

// An angle that may be more than a turn, or negative, as an Angle.
Angle Wrapped(std::int64_t angle) noexcept { return static_cast<Angle>(static_cast<std::uint64_t>(angle)); }

}  // namespace

PathFlattener::PathFlattener(LineSink& sink, const Matrix& matrix, Fixed tolerance) noexcept
    : sink_(&sink),
      matrix_(matrix),
      largestScale_(LargestScale(matrix)),
      tolerance_(std::max<Fixed>(tolerance, 1)),
      flatness_(16 * static_cast<std::uint64_t>(tolerance_) * static_cast<std::uint64_t>(tolerance_)) {}

Point PathFlattener::InPixels(Point point) noexcept { return Apply(matrix_, point, clamped_); }

void PathFlattener::Bound(Point point) noexcept {
  if (!hasBounds_) {
    hasBounds_ = true;
    boundsFrom_ = point;
    boundsTo_ = point;
    return;
  }
  boundsFrom_ = {.x = std::min(boundsFrom_.x, point.x), .y = std::min(boundsFrom_.y, point.y)};
  boundsTo_ = {.x = std::max(boundsTo_.x, point.x), .y = std::max(boundsTo_.y, point.y)};
}

void PathFlattener::Line(Point to) noexcept {
  sink_->LineTo(to);
  currentPixels_ = to;
  ++lines_;
}

void PathFlattener::MoveTo(Point to) noexcept {
  Bound(to);
  current_ = to;
  start_ = to;
  currentPixels_ = InPixels(to);
  startPixels_ = currentPixels_;
  sink_->MoveTo(currentPixels_);
}

void PathFlattener::LineTo(Point to) noexcept {
  Bound(to);
  current_ = to;
  Line(InPixels(to));
}

void PathFlattener::Close() noexcept {
  sink_->Close();
  current_ = start_;
  currentPixels_ = startPixels_;
}

void PathFlattener::KeepTo(Point topLeft, Point bottomRight) noexcept {
  kept_ = true;
  keptFrom_ = topLeft;
  keptTo_ = bottomRight;
}

// A curve never goes outside its control points, and a straight line
// between two points on one side of an edge stays on that side.
bool PathFlattener::Outside(Point a, Point b, Point c, Point d) const noexcept {
  if (!kept_) {
    return false;
  }
  const bool above = a.y <= keptFrom_.y && b.y <= keptFrom_.y && c.y <= keptFrom_.y && d.y <= keptFrom_.y;
  const bool below = a.y >= keptTo_.y && b.y >= keptTo_.y && c.y >= keptTo_.y && d.y >= keptTo_.y;
  const bool left = a.x <= keptFrom_.x && b.x <= keptFrom_.x && c.x <= keptFrom_.x && d.x <= keptFrom_.x;
  const bool right = a.x >= keptTo_.x && b.x >= keptTo_.x && c.x >= keptTo_.x && d.x >= keptTo_.x;
  return above || below || left || right;
}

// The flattener halves a curve, and halves each half, until every piece is flat
// enough to be a line. The pieces not yet examined wait in a small array, which
// never holds more than one piece for each level of halving, because the
// flattener always examines the first half of a piece before the second.

void PathFlattener::QuadTo(Point control, Point to) noexcept {
  Curve curve;
  BeginQuad(curve, control, to);
  while (curve.count > 0) {
    CurveStep(curve);
  }
}

void PathFlattener::CubicTo(Point control1, Point control2, Point to) noexcept {
  Curve curve;
  BeginCubic(curve, control1, control2, to);
  while (curve.count > 0) {
    CurveStep(curve);
  }
}

void PathFlattener::BeginQuad(Curve& curve, Point control, Point to) noexcept {
  Bound(control);
  Bound(to);
  const Point pull = InPixels(control);
  const Point end = InPixels(to);
  current_ = to;
  if (Outside(currentPixels_, pull, end, end)) {
    Line(end);
    return;
  }
  curve.cubic = false;
  curve.count = 1;
  curve.waiting[0] = {.p0 = currentPixels_, .p1 = pull, .p2 = end};
}

void PathFlattener::BeginCubic(Curve& curve, Point control1, Point control2, Point to) noexcept {
  Bound(control1);
  Bound(control2);
  Bound(to);
  const Point pull1 = InPixels(control1);
  const Point pull2 = InPixels(control2);
  const Point end = InPixels(to);
  current_ = to;
  if (Outside(currentPixels_, pull1, pull2, end)) {
    Line(end);
    return;
  }
  curve.cubic = true;
  curve.count = 1;
  curve.waiting[0] = {.p0 = currentPixels_, .p1 = pull1, .p2 = pull2, .p3 = end};
}

void PathFlattener::CurveStep(Curve& curve) noexcept {
  // Each halving leaves one more half waiting.
  static_assert(std::tuple_size_v<decltype(Curve::waiting)> == std::size_t{kDeepest} + 1);
  auto& waiting = curve.waiting;
  auto& count = curve.count;
  const Curve::Piece piece = waiting[--count];
  if (!curve.cubic) {
    const std::int64_t x = std::int64_t{piece.p0.x} - (2 * std::int64_t{piece.p1.x}) + piece.p2.x;
    const std::int64_t y = std::int64_t{piece.p0.y} - (2 * std::int64_t{piece.p1.y}) + piece.p2.y;
    if (piece.depth >= kDeepest || Within(x, y, 0, 0, flatness_)) {
      Line(piece.p2);
      return;
    }
    const Point a = Middle(piece.p0, piece.p1);
    const Point b = Middle(piece.p1, piece.p2);
    const Point middle = Middle(a, b);
    const auto depth = static_cast<std::uint8_t>(piece.depth + 1);
    waiting[count] = {.p0 = middle, .p1 = b, .p2 = piece.p2, .depth = depth};
    waiting[count + 1] = {.p0 = piece.p0, .p1 = a, .p2 = middle, .depth = depth};
    count += 2;
  } else {
    const std::int64_t x1 = (3 * std::int64_t{piece.p1.x}) - (2 * std::int64_t{piece.p0.x}) - piece.p3.x;
    const std::int64_t y1 = (3 * std::int64_t{piece.p1.y}) - (2 * std::int64_t{piece.p0.y}) - piece.p3.y;
    const std::int64_t x2 = (3 * std::int64_t{piece.p2.x}) - (2 * std::int64_t{piece.p3.x}) - piece.p0.x;
    const std::int64_t y2 = (3 * std::int64_t{piece.p2.y}) - (2 * std::int64_t{piece.p3.y}) - piece.p0.y;
    if (piece.depth >= kDeepest || Within(x1, y1, x2, y2, flatness_)) {
      Line(piece.p3);
      return;
    }
    const Point a = Middle(piece.p0, piece.p1);
    const Point b = Middle(piece.p1, piece.p2);
    const Point c = Middle(piece.p2, piece.p3);
    const Point d = Middle(a, b);
    const Point e = Middle(b, c);
    const Point middle = Middle(d, e);
    const auto depth = static_cast<std::uint8_t>(piece.depth + 1);
    waiting[count] = {.p0 = middle, .p1 = e, .p2 = c, .p3 = piece.p3, .depth = depth};
    waiting[count + 1] = {.p0 = piece.p0, .p1 = a, .p2 = d, .p3 = middle, .depth = depth};
    count += 2;
  }
}

void PathFlattener::Steps::Reset() noexcept {
  count_ = 0;
  reversed_ = false;
  overflow_ = false;
  curve_.count = 0;
}

void PathFlattener::Steps::Push(const Command& command) noexcept {
  if (count_ < commands_.size()) {
    commands_[count_++] = command;
  } else {
    overflow_ = true;
  }
}

void PathFlattener::Steps::MoveTo(Point to) noexcept { Push({.kind = Kind::kMove, .to = to}); }
void PathFlattener::Steps::LineTo(Point to) noexcept { Push({.kind = Kind::kLine, .to = to}); }
void PathFlattener::Steps::Close() noexcept { Push({.kind = Kind::kClose}); }

void PathFlattener::Steps::QuadTo(Point control, Point to) noexcept {
  Push({.kind = Kind::kQuad, .a = control, .to = to});
}

void PathFlattener::Steps::CubicTo(Point control1, Point control2, Point to) noexcept {
  Push({.kind = Kind::kCubic, .a = control1, .b = control2, .to = to});
}

void PathFlattener::Steps::ArcTo(Fixed radiusX, Fixed radiusY, Angle turn, bool largeArc, bool sweep,
                                 Point to) noexcept {
  Push({.kind = Kind::kArc,
        .large = largeArc,
        .sweep = sweep,
        .a = {.x = radiusX, .y = radiusY},
        .to = to,
        .turn = turn});
}

bool PathFlattener::Steps::Step(PathFlattener& out) noexcept {
  if (curve_.count != 0) {
    out.CurveStep(curve_);
    return true;
  }
  if (count_ == 0) {
    reversed_ = false;
    return false;
  }
  // Consume commands off the back so an arc can put its cubics there.
  const auto commands = std::span(commands_).first(count_);
  if (!reversed_) {
    std::reverse(commands.begin(), commands.end());
    reversed_ = true;
  }
  const Command command = commands.back();
  --count_;
  switch (command.kind) {
    case Kind::kMove:
      out.MoveTo(command.to);
      break;
    case Kind::kLine:
      out.LineTo(command.to);
      break;
    case Kind::kClose:
      out.Close();
      break;
    case Kind::kQuad:
      out.BeginQuad(curve_, command.a, command.to);
      break;
    case Kind::kCubic:
      out.BeginCubic(curve_, command.a, command.b, command.to);
      break;
    case Kind::kArc: {
      const auto before = count_;
      out.Arc(*this, command.a.x, command.a.y, command.turn, command.large, command.sweep, command.to);
      const auto added = std::span(commands_).subspan(before, count_ - before);
      std::reverse(added.begin(), added.end());
      break;
    }
  }
  return true;
}

// `halfX` and `halfY` are half the vector between an arc's two ends, along the
// two axes of its ellipse. Between two points that close together on an
// ellipse, the shorter arc lies no further from the straight line than twice
// (half / smaller radius) squared times the larger radius. If that distance
// times the matrix's largest scale is at most half the tolerance, the arc is
// within the tolerance of the line in pixels, and the line is enough. Both
// divisions round up, so the distance computed here is never less than the real
// one: the square of a small ratio, multiplied by a long radius, can be many
// pixels.
bool PathFlattener::NearlyStraight(Fixed halfX, Fixed halfY, Fixed radiusX, Fixed radiusY) const noexcept {
  const std::int64_t half = std::max(Size(halfX), Size(halfY));
  const std::int64_t smaller = std::min(radiusX, radiusY);
  const std::int64_t larger = std::max(radiusX, radiusY);
  if (half >= smaller) {
    return false;
  }
  const auto ratio = static_cast<std::uint64_t>(((half * kCoefficientOne) + smaller - 1) / smaller);
  const auto reach =
      static_cast<std::uint64_t>(ShiftDown((larger * largestScale_) + kCoefficientOne - 1, kCoefficientBits));
  // Compares 2 * ratio^2 * reach with half the tolerance, where the ratio is in
  // units of 1 / kCoefficientOne. The product of the three could overflow, so
  // the code divides by one of them instead. A tolerance above kMostTolerance,
  // wider than any picture, counts as kMostTolerance.
  constexpr Fixed kMostTolerance = 8192 * kFixedOne;
  constexpr unsigned kShift = (2 * kCoefficientBits) - 2;
  const std::uint64_t most = static_cast<std::uint64_t>(std::min(tolerance_, kMostTolerance)) << kShift;
  return reach == 0 || ratio * ratio <= most / reach;
}

// ArcTo() computes the arc on the circle of radius one that the ellipse is
// stretched from. There, the two ends are two points of the circle, the arc is
// the way around from one to the other, and each piece of the arc is a curve
// whose control points are easy to place. It then stretches and rotates each
// piece onto the ellipse and draws it as any other curve.
//
// It finds the ellipse from the arc's two ends, its radii and its flags, and
// handles radii too short to reach, by the method in the SVG specification's
// notes on implementing arcs, carried out here in integers.
void PathFlattener::ArcTo(Fixed radiusX, Fixed radiusY, Angle turn, bool largeArc, bool sweep, Point to) noexcept {
  Arc(*this, radiusX, radiusY, turn, largeArc, sweep, to);
}

void PathFlattener::Arc(PathSink& curves, Fixed radiusX, Fixed radiusY, Angle turn, bool largeArc, bool sweep,
                        Point to) noexcept {
  // Only the arc's ends count toward the bounds, so the bounds fall short of an
  // arc that bulges past them. The renderer draws its ellipses as quarter arcs,
  // whose ends are their furthest points.
  Bound(to);
  const Point from = current_;
  if (from == to) {
    return;
  }
  if (radiusX <= 0 || radiusY <= 0) {
    LineTo(to);
    return;
  }

  // Half the vector from the end back to the start, along the ellipse's own
  // axes: as a Fixed, and kFiner bits finer.
  const SinCos axes = SinCosOf(turn);
  const std::int64_t backX = std::int64_t{from.x} - to.x;
  const std::int64_t backY = std::int64_t{from.y} - to.y;
  const std::int64_t fineX = ShiftDown((axes.cos * backX) + (axes.sin * backY), kUnitBits + 1 - kFiner);
  const std::int64_t fineY = ShiftDown((axes.cos * backY) - (axes.sin * backX), kUnitBits + 1 - kFiner);
  const Fixed halfX = Clamp32(ShiftDown(fineX, kFiner), clamped_);
  const Fixed halfY = Clamp32(ShiftDown(fineY, kFiner), clamped_);
  if ((halfX == 0 && halfY == 0) || (!largeArc && NearlyStraight(halfX, halfY, radiusX, radiusY))) {
    LineTo(to);
    return;
  }

  // The same half vector on the circle: (u, v), each component divided by its
  // own radius. Its direction and its length come from the two components
  // scaled to a size that can be squared.
  const std::int64_t u = InRadii(fineX, radiusX);
  const std::int64_t v = InRadii(fineY, radiusY);
  Fitted across = Fit(u, v);
  if (across.x == 0 && across.y == 0) {
    // The two ends are too close together, relative to the radii, for (u, v) to
    // have a direction. The two halves, each multiplied by the other axis's
    // radius, have the same direction.
    across = Fit(std::int64_t{halfX} * radiusY, std::int64_t{halfY} * radiusX);
  }
  const auto length =
      static_cast<std::int64_t>(SquareRoot(static_cast<std::uint64_t>((across.x * across.x) + (across.y * across.y))));
  const std::int64_t directionX = (across.x * kUnitOne) / length;
  const std::int64_t directionY = (across.y * kUnitOne) / length;

  Ellipse ellipse{.radiusX = radiusX,
                  .radiusY = radiusY,
                  .axes = axes,
                  .middleX = ShiftDown(std::int64_t{from.x} + to.x, 1),
                  .middleY = ShiftDown(std::int64_t{from.y} + to.y, 1)};
  // Where the arc starts on the circle, and how far around it goes: positive
  // for a turn from the x axis towards the y axis.
  std::int64_t startX = directionX;
  std::int64_t startY = directionY;
  std::int64_t round = 0;
  bool reaches = false;
  if (Size(u) <= kUnitOne && Size(v) <= kUnitOne) {
    const auto square = static_cast<std::uint64_t>((u * u) + (v * v));
    if (square <= kUnitSquared) {
      // The circle can reach from one end to the other. Its center lies off to
      // one side of the line between them, and the two flags choose which side.
      reaches = true;
      const auto distance = static_cast<std::int64_t>(SquareRoot(kUnitSquared - square));
      const std::int64_t side = largeArc != sweep ? 1 : -1;
      ellipse.offsetX = side * InUnits(distance * directionY);
      ellipse.offsetY = -side * InUnits(distance * directionX);
      startX = u - ellipse.offsetX;
      startY = v - ellipse.offsetY;
      bool unused = false;
      const Angle startAngle = AngleOf(Clamp32(startY, unused), Clamp32(startX, unused));
      const Angle endAngle = AngleOf(Clamp32(-v - ellipse.offsetY, unused), Clamp32(-u - ellipse.offsetX, unused));
      Angle way = sweep ? endAngle - startAngle : startAngle - endAngle;
      // Rounding can make an angle of almost nothing look like almost a whole
      // turn, and the reverse. `largeArc` distinguishes the two.
      if (!largeArc && way > kHalfTurn) {
        way = way > kHalfTurn + kQuarterTurn ? 0 : kHalfTurn;
      }
      if (largeArc && way < kHalfTurn) {
        way = way < kQuarterTurn ? UINT32_MAX : kHalfTurn;
      }
      round = sweep ? std::int64_t{way} : -std::int64_t{way};
    }
  }
  if (!reaches) {
    // The radii are too short for the ellipse to reach from one end to the
    // other: (u, v) is longer than one. Multiplying them by its length makes
    // them just long enough, and puts the two ends opposite each other with the
    // ellipse's center between them.
    ellipse.radiusX = Lengthened(radiusX, length, across.shift, clamped_);
    ellipse.radiusY = Lengthened(radiusY, length, across.shift, clamped_);
    round = sweep ? std::int64_t{kHalfTurn} : -std::int64_t{kHalfTurn};
  }
  if (round == 0) {
    LineTo(to);
    return;
  }

  // Pieces of an eighth of a turn or less. A curve approximates an eighth of a
  // circle of radius one to within four parts in a million, and a sixteenth of
  // a circle sixty-four times more closely. Four parts in a million of a large
  // ellipse is too large a fraction of a pixel, so a large ellipse gets smaller
  // pieces.
  constexpr std::int64_t kLarge = 16777216;        // 4,096 pixels.
  constexpr std::int64_t kVeryLarge = 1073741824;  // 262,144 pixels.
  const std::int64_t reach = ShiftDown(std::max(ellipse.radiusX, ellipse.radiusY) * largestScale_, kCoefficientBits);
  const std::int64_t most = reach > kVeryLarge ? kEighthTurn / 4 : (reach > kLarge ? kEighthTurn / 2 : kEighthTurn);
  const std::int64_t pieces = (Size(round) + most - 1) / most;
  // A curve's control points lie off its ends, along the circle, by four thirds
  // of the tangent of a quarter of the angle that the curve covers.
  const std::int64_t step = round / pieces;
  const SinCos quarter = SinCosOf(Wrapped(step / 4));
  const std::int64_t handle = (((std::int64_t{quarter.sin} * kUnitOne) / quarter.cos) * 4) / 3;
  bool unused = false;
  const Angle startAngle = AngleOf(Clamp32(startY, unused), Clamp32(startX, unused));
  SinCos at = SinCosOf(startAngle);
  for (std::int64_t piece = 1; piece <= pieces; ++piece) {
    const SinCos next = SinCosOf(startAngle + Wrapped(step * piece));
    const Point control1 = ellipse.At(at.cos - InUnits(handle * at.sin), at.sin + InUnits(handle * at.cos), clamped_);
    const Point control2 =
        ellipse.At(next.cos + InUnits(handle * next.sin), next.sin - InUnits(handle * next.cos), clamped_);
    curves.CubicTo(control1, control2, piece == pieces ? to : ellipse.At(next.cos, next.sin, clamped_));
    at = next;
  }
}

}  // namespace bn::draw
