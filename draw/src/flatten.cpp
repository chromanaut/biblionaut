#include "draw/flatten.h"

#include <algorithm>
#include <bit>
#include <cstddef>
#include <span>
#include <tuple>

namespace bn::draw {

namespace {

// The largest number of times that the flattener halves a curve.
constexpr std::uint8_t kDeepest = 10;
static_assert(PathFlattener::kMostLinesPerCurve == 1U << kDeepest);
// An arc of a whole turn becomes at most thirty-two curves.
static_assert(PathFlattener::kMostLinesPerArc == 32 * PathFlattener::kMostLinesPerCurve);

// The square of kUnitOne.
constexpr std::uint64_t kUnitSquared = 1152921504606846976;

std::int64_t Size(std::int64_t value) noexcept { return value < 0 ? -value : value; }

Point Middle(Point a, Point b) noexcept {
  return {.x = static_cast<Fixed>(ShiftDown(std::int64_t{a.x} + b.x, 1)),
          .y = static_cast<Fixed>(ShiftDown(std::int64_t{a.y} + b.y, 1))};
}

// Returns whether a curve stays within the tolerance of the straight line
// between its ends. (x1, y1) and (x2, y2) are the offsets of the two control
// points from their places on a straight line. The caller scales them so that
// the curve's distance from the line is at most a quarter of the longer offset.
// The function combines the larger horizontal and the larger vertical distance,
// which can only make the flattener divide a curve more often than necessary.
// `flatness` is sixteen times the square of the tolerance.
bool Within(std::int64_t x1, std::int64_t y1, std::int64_t x2, std::int64_t y2, std::uint64_t flatness) noexcept {
  // A curve with an offset this large is not flat, and the squares might not
  // fit.
  constexpr std::int64_t kTooFar = 1073741824;
  const std::int64_t across = std::max(Size(x1), Size(x2));
  const std::int64_t down = std::max(Size(y1), Size(y2));
  if (across >= kTooFar || down >= kTooFar) {
    return false;
  }
  return static_cast<std::uint64_t>((across * across) + (down * down)) <= flatness;
}

// Two numbers, scaled so that the sum of their squares fits. The true values
// are these times two to the power of `shift`.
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
  // Scale the larger number to 29 bits, so that the sum of the squares fits.
  const int shift = std::bit_width(larger) - 29;
  if (shift > 0) {
    return {.x = ShiftDown(x, shift), .y = ShiftDown(y, shift), .shift = shift};
  }
  const auto factor = 1U << static_cast<unsigned>(-shift);
  return {.x = x * factor, .y = y * factor, .shift = shift};
}

// The number of extra bits, compared with a Fixed, in half the vector between
// an arc's ends. The flattener computes the ends' places on the ellipse from
// that vector. On a long, thin ellipse, the ratio of the axes multiplies the
// rounding error across the short axis, and the ratio can be more than a
// thousand.
constexpr int kFiner = 16;

// Returns `fine`, which is kFiner bits finer than a Fixed, divided by `radius`,
// as a Unit. If the radius is negligible compared with `fine`, returns a very
// large number.
std::int64_t InRadii(std::int64_t fine, std::int64_t radius) noexcept {
  constexpr std::uint64_t kFarOff = 2305843009213693952;
  constexpr std::uint64_t kFinerOne = 65536;
  // Shift both numbers down until they are under 2^31, which keeps their ratio
  // and leaves room to multiply by kUnitOne.
  auto over = static_cast<std::uint64_t>(Size(fine));
  std::uint64_t under = static_cast<std::uint64_t>(radius) * kFinerOne;
  const int width = std::bit_width(over | under);
  if (width > 31) {
    const auto shift = static_cast<unsigned>(width - 31);
    over >>= shift;
    under >>= shift;
  }
  const auto ratio =
      static_cast<std::int64_t>(under == 0 ? kFarOff : (over * static_cast<std::uint64_t>(kUnitOne)) / under);
  return fine < 0 ? -ratio : ratio;
}

// Returns `radius` times `length` times two to the power of `shift`, where
// `length` is a Unit: a radius that is just long enough to reach the arc's end.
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
  // Rounding must not make the radius shorter than it was.
  return std::max(radius, static_cast<std::int64_t>(longer));
}

// Returns the product of a number and a Unit, in the units of the number.
std::int64_t InUnits(std::int64_t product) noexcept { return ShiftDown(product, kUnitBits); }

// The ellipse of an arc.
struct Ellipse {
  std::int64_t radiusX = 0;
  std::int64_t radiusY = 0;
  SinCos axes;  // The rotation of the ellipse's axes.
  // The midpoint between the arc's two ends, as a Fixed, and the offset of the
  // ellipse's center from it. The offset is in the coordinates of the unit
  // circle. The ellipse is a stretched and rotated copy of that circle.
  std::int64_t middleX = 0;
  std::int64_t middleY = 0;
  std::int64_t offsetX = 0;
  std::int64_t offsetY = 0;

  // Returns the point of the ellipse for a point of the unit circle.
  Point At(std::int64_t x, std::int64_t y, bool& clamped) const noexcept {
    const std::int64_t alongX = ShiftDown(radiusX * (x + offsetX), kUnitBits);
    const std::int64_t alongY = ShiftDown(radiusY * (y + offsetY), kUnitBits);
    return {.x = Clamp32(middleX + InUnits(axes.cos * alongX) - InUnits(axes.sin * alongY), clamped),
            .y = Clamp32(middleY + InUnits(axes.sin * alongX) + InUnits(axes.cos * alongY), clamped)};
  }
};

// Returns the Angle of an angle that may be negative or more than a turn.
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

// A curve is always inside the convex hull of its ends and control points. So
// if all four points are on one side of an edge, the curve and the line between
// its ends are also on that side.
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
// enough to be a line. It examines the first half of a piece before the second,
// so at most one piece per level of halving waits in Curve::waiting.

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
  // Each halving leaves one more piece waiting.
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
  // Consume the commands from the back, so that an arc can put its curves
  // there.
  const auto commands = std::span(commands_).first(count_);
  if (!reversed_) {
    std::ranges::reverse(commands);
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
      std::ranges::reverse(added);
      break;
    }
  }
  return true;
}

// `halfX` and `halfY` are half the vector between an arc's two ends, along the
// axes of its ellipse. If the larger of the two, `half`, is less than the
// smaller radius, the shorter arc is close to the straight line. Its distance
// from the line is at most twice the square of (half / smaller radius) times
// the larger radius. If that distance times the matrix's largest scale is at
// most half the tolerance, a line is close enough.
//
// Both divisions round up, so that the computed distance is never less than the
// real one. A rounding error in the small ratio, multiplied by a long radius,
// could be many pixels.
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
  // Compare 2 * ratio^2 * reach with half the tolerance, where the ratio is in
  // units of 1 / kCoefficientOne. The product could overflow, so divide by
  // `reach` instead. A tolerance above kMostTolerance, which is wider than any
  // picture, counts as kMostTolerance.
  constexpr Fixed kMostTolerance = 8192 * kFixedOne;
  constexpr unsigned kShift = (2 * kCoefficientBits) - 2;
  const std::uint64_t most = static_cast<std::uint64_t>(std::min(tolerance_, kMostTolerance)) << kShift;
  return reach == 0 || ratio * ratio <= most / reach;
}

// The flattener computes an arc on the unit circle, because the ellipse is a
// stretched and rotated copy of that circle. There, the arc is a rotation from
// one point of the circle to another, and the control points of each piece are
// easy to compute. The flattener then maps each piece onto the ellipse, and
// draws it like any other curve.
//
// SVG's implementation notes for elliptical arcs describe how to find the
// ellipse, and how to lengthen radii that are too short. This code does both in
// integers.
void PathFlattener::ArcTo(Fixed radiusX, Fixed radiusY, Angle turn, bool largeArc, bool sweep, Point to) noexcept {
  Arc(*this, radiusX, radiusY, turn, largeArc, sweep, to);
}

void PathFlattener::Arc(PathSink& curves, Fixed radiusX, Fixed radiusY, Angle turn, bool largeArc, bool sweep,
                        Point to) noexcept {
  // The curves below add their control points to the bounds, so that the bounds
  // contain the whole arc.
  Bound(to);
  const Point from = current_;
  if (from == to) {
    return;
  }
  if (radiusX <= 0 || radiusY <= 0) {
    LineTo(to);
    return;
  }

  // Half the vector from the end back to the start, along the ellipse's axes:
  // kFiner bits finer than a Fixed, and as a Fixed.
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

  // The same half vector on the unit circle: (u, v), each component divided by
  // its radius. Fit() scales (u, v) so that the sum of the squares fits, and
  // the code below computes the vector's length and direction from the result.
  const std::int64_t u = InRadii(fineX, radiusX);
  const std::int64_t v = InRadii(fineY, radiusY);
  Fitted across = Fit(u, v);
  if (across.x == 0 && across.y == 0) {
    // The ends are too close together, relative to the radii, for (u, v) to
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
  // The arc's start on the unit circle, and the angle from its start to its
  // end. A positive `round` is a rotation from the x axis toward the y axis.
  std::int64_t startX = directionX;
  std::int64_t startY = directionY;
  std::int64_t round = 0;
  bool reaches = false;
  if (Size(u) <= kUnitOne && Size(v) <= kUnitOne) {
    const auto square = static_cast<std::uint64_t>((u * u) + (v * v));
    if (square <= kUnitSquared) {
      // The radii are long enough for the ellipse to pass through both ends.
      // Its center is to one side of the line between the ends, and the two
      // flags choose the side.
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
      // Rounding can turn an angle near zero into almost a whole turn, and the
      // reverse. `largeArc` distinguishes the two.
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
    // The radii are too short for the ellipse to pass through both ends,
    // because (u, v) is longer than one. Multiply them by that length, so that
    // they just reach. The center is then midway between the ends.
    ellipse.radiusX = Lengthened(radiusX, length, across.shift, clamped_);
    ellipse.radiusY = Lengthened(radiusY, length, across.shift, clamped_);
    round = sweep ? std::int64_t{kHalfTurn} : -std::int64_t{kHalfTurn};
  }
  if (round == 0) {
    LineTo(to);
    return;
  }

  // Divide the arc into pieces of an eighth of a turn or less. A curve
  // approximates an eighth of the unit circle to within four parts in a
  // million, and it approximates a sixteenth sixty-four times more closely. On
  // a large ellipse, four parts in a million is too large a fraction of a
  // pixel, so the pieces are smaller.
  constexpr std::int64_t kLarge = 16777216;        // 4,096 pixels.
  constexpr std::int64_t kVeryLarge = 1073741824;  // 262,144 pixels.
  const std::int64_t reach = ShiftDown(std::max(ellipse.radiusX, ellipse.radiusY) * largestScale_, kCoefficientBits);
  const std::int64_t most = reach > kVeryLarge ? kEighthTurn / 4 : (reach > kLarge ? kEighthTurn / 2 : kEighthTurn);
  const std::int64_t pieces = (Size(round) + most - 1) / most;
  // Each control point is on the circle's tangent line at one end of the piece.
  // Its distance from that end is 4/3 * tan(angle / 4), where `angle` is the
  // angle of the piece.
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
