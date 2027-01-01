#include "draw/stroke.h"

#include <algorithm>
#include <cstdint>

namespace bn::draw {

namespace {

constexpr int kWayBits = 30;
constexpr std::int64_t kWayOne = 1073741824;
// The largest miter limit that the stroker uses, so that the limit's square
// fits. Only a corner of less than a thousandth of a turn has a longer miter.
constexpr Fixed kLongestMiter = 16777216;

std::int64_t Size(std::int64_t value) noexcept { return value < 0 ? -value : value; }

// The direction from one point to another, in 2^30ths, and the distance.
struct Between {
  std::int64_t x = 0;
  std::int64_t y = 0;
  std::int64_t length = 0;
};

Between Measure(Point from, Point to) noexcept {
  std::int64_t x = std::int64_t{to.x} - from.x;
  std::int64_t y = std::int64_t{to.y} - from.y;
  // Shift both down until the sum of their squares fits.
  int shift = 0;
  while (Size(x) >= 2147483648 || Size(y) >= 2147483648) {
    x = ShiftDown(x, 1);
    y = ShiftDown(y, 1);
    ++shift;
  }
  const std::int64_t length = SquareRoot(static_cast<std::uint64_t>((x * x) + (y * y)));
  if (length == 0) {
    return {};
  }
  return {.x = (x * kWayOne) / length,
          .y = (y * kWayOne) / length,
          .length = length * static_cast<std::int64_t>(std::uint64_t{1} << static_cast<unsigned>(shift))};
}

}  // namespace

void Stroker::Begin(PathSink& out, const StrokeStyle& style, Progress* progress) noexcept {
  *this = Stroker();
  progress_ = progress;
  if (progress_) {
    *progress_ = {};
  }
  out_ = &out;
  style_ = style;
  style_.miterLimit = std::clamp<Fixed>(style.miterLimit, kFixedOne, kLongestMiter);
  half_ = std::max<Fixed>(style.width, 0) / 2;

  // A pattern with a negative length, or with a sum of 0, makes a solid stroke.
  const std::uint8_t count = std::min<std::uint8_t>(style.dashCount, StrokeStyle::kMostDashes);
  std::int64_t sum = 0;
  bool negative = false;
  for (std::uint8_t i = 0; i < count; ++i) {
    negative = negative || style.dashes[i] < 0;
    sum += style.dashes[i];
  }
  dashed_ = count > 0 && !negative && sum > 0;
  if (dashed_) {
    style_.dashCount = count;
    dashTotal_ = static_cast<std::uint8_t>(count % 2 == 1 ? 2 * count : count);
    dashCycle_ = count % 2 == 1 ? 2 * sum : sum;
  }
}

void Stroker::Finish() noexcept {
  if (inPart_) {
    PieceEnd(false);
    EmitHeldStart();
    inPart_ = false;
  }
}

void Stroker::MoveTo(Point to) noexcept {
  Finish();
  StartPart(to);
}

void Stroker::LineTo(Point to) noexcept {
  if (!inPart_) {
    StartPart(current_);
  }
  Segment(to);
}

void Stroker::Close() noexcept {
  if (!inPart_) {
    return;
  }
  partHasSegment_ = true;
  if (current_ != partStart_) {
    Segment(partStart_);
    if (progress_ && progress_->length != 0) {
      progress_->closing = true;
      return;
    }
  }
  EndClosedPart();
}

void Stroker::EndClosedPart() noexcept {
  if (inPiece_ && pieceFromStart_) {
    // The piece begins where the subpath does, and reaches its end, so the
    // subpath has a corner there and no ends.
    PieceEnd(true);
  } else if (startHeld_ && inPiece_ && pieceHasLine_) {
    // The dash that reaches the subpath's end and the dash at its start are one
    // dash, with a corner between them. SVG 2's algorithm gives each dash an
    // end there, but rsvg-convert and Skia join the two, as this code does.
    JoinHeldStart();
  } else {
    PieceEnd(false);
    EmitHeldStart();
  }
  inPart_ = false;
  current_ = partStart_;
}

void Stroker::StartPart(Point at) noexcept {
  inPart_ = true;
  partHasSegment_ = false;
  partStart_ = at;
  current_ = at;
  pieceFromStart_ = false;
  startHeld_ = false;
  if (dashed_) {
    std::int64_t into = style_.dashOffset % dashCycle_;
    if (into < 0) {
      into += dashCycle_;
    }
    dashIndex_ = 0;
    dashLeft_ = style_.dashes[0];
    // A dash without length at the very start counts as a dash, and becomes a
    // dot.
    while (into > 0 && into >= dashLeft_) {
      into -= dashLeft_;
      dashIndex_ = static_cast<std::uint8_t>((dashIndex_ + 1) % dashTotal_);
      dashLeft_ = style_.dashes[dashIndex_ % style_.dashCount];
    }
    dashLeft_ -= into;
    dashOn_ = dashIndex_ % 2 == 0;
    if (!dashOn_) {
      return;
    }
    if (dashesBegun_ == kMostDashesPerOutline) {
      dashesCut_ = true;
      dashed_ = false;
    } else {
      ++dashesBegun_;
    }
  }
  PieceBegin(at);
  pieceFromStart_ = true;
}

void Stroker::Segment(Point to) noexcept {
  partHasSegment_ = true;
  const Between between = Measure(current_, to);
  if (between.length == 0) {
    return;
  }
  const Way way = {.x = between.x, .y = between.y};
  if (!dashed_) {
    PieceLine(current_, to, way, between.length);
    current_ = to;
    return;
  }
  segmentWay_ = way;
  Progress local;
  Progress& part = progress_ ? *progress_ : local;
  part = {.from = current_, .to = to, .length = between.length};
  do {
    DashStep(part);
  } while (!progress_ && part.length != 0);
}

bool Stroker::Continue() noexcept {
  if (!progress_ || progress_->length == 0) {
    return false;
  }
  DashStep(*progress_);
  if (progress_->length == 0 && progress_->closing) {
    EndClosedPart();
  }
  return true;
}

void Stroker::DashStep(Progress& part) noexcept {
  // Keep the line's start and direction across pauses. A direction computed
  // again from a rounded dash end would move the later dashes.
  const Way& way = segmentWay_;
  const auto along = [this, &way](std::int64_t distance) noexcept {
    return Point{.x = Clamp32(current_.x + ShiftDown(way.x * distance, kWayBits), clamped_),
                 .y = Clamp32(current_.y + ShiftDown(way.y * distance, kWayBits), clamped_)};
  };
  auto& at = part.at;
  Point& from = part.from;
  const Point to = part.to;
  while (true) {
    if (dashLeft_ == 0) {
      if (dashOn_) {
        DashEnd();
      }
      dashIndex_ = static_cast<std::uint8_t>((dashIndex_ + 1) % dashTotal_);
      dashLeft_ = style_.dashes[dashIndex_ % style_.dashCount];
      dashOn_ = !dashOn_;
      if (dashOn_) {
        if (dashesBegun_ == kMostDashesPerOutline) {
          dashesCut_ = true;
          dashed_ = false;
          PieceBegin(from);
          if (from != to) {
            PieceLine(from, to, way, part.length - at);
          }
          current_ = to;
          part.length = 0;
          return;
        }
        ++dashesBegun_;
        PieceBegin(from);
      }
      return;
    }
    if (at == part.length) {
      break;
    }
    const std::int64_t take = std::min(dashLeft_, part.length - at);
    at += take;
    dashLeft_ -= take;
    const Point here = at == part.length ? to : along(at);
    if (dashOn_ && here != from) {
      PieceLine(from, here, way, take);
    }
    from = here;
  }
  current_ = to;
  part.length = 0;
}

void Stroker::PieceBegin(Point at) noexcept {
  inPiece_ = true;
  pieceFromStart_ = false;
  pieceHasLine_ = false;
  hasLast_ = false;
  pieceStart_ = at;
}

void Stroker::DashEnd() noexcept {
  if (!pieceFromStart_ || !pieceHasLine_) {
    PieceEnd(false);
    return;
  }
  // The subpath began with this dash. Hold the dash's first line, because the
  // end of the subpath determines whether the dash begins with an end or with a
  // corner.
  inPiece_ = false;
  startHeld_ = true;
  heldStart_ = {
      .way = first_.way, .length = first_.length, .end = hasLast_ ? first_.end : Square(first_.to, first_.way)};
  if (hasLast_) {
    Emit(last_.start, Square(last_.to, last_.way));
  }
  const Line& final = hasLast_ ? last_ : first_;
  Cap(final.to, final.way);
}

void Stroker::EmitHeldStart() noexcept {
  if (!startHeld_) {
    return;
  }
  startHeld_ = false;
  Emit(Square(partStart_, heldStart_.way), heldStart_.end);
  Cap(partStart_, {.x = -heldStart_.way.x, .y = -heldStart_.way.y});
}

void Stroker::JoinHeldStart() noexcept {
  startHeld_ = false;
  inPiece_ = false;
  const Line& final = hasLast_ ? last_ : first_;
  Edge end;
  Edge start;
  Join(partStart_, final, heldStart_.way, heldStart_.length, end, start);
  Emit(start, heldStart_.end);
  // The start of the dash at the subpath's end is not joined, so it needs an
  // end.
  const Edge open = Square(pieceStart_, first_.way);
  if (hasLast_) {
    Emit(open, first_.end);
    Emit(last_.start, end);
  } else {
    Emit(open, end);
  }
  Cap(pieceStart_, {.x = -first_.way.x, .y = -first_.way.y});
}

Stroker::Edge Stroker::Square(Point at, const Way& way) noexcept {
  return {.left = Off(at, -way.y, way.x), .right = Off(at, way.y, -way.x), .middle = at, .hasMiddle = false};
}

void Stroker::Emit(const Edge& start, const Edge& end) noexcept {
  // Go forward along the left side and back along the right, so that every
  // piece winds the same way.
  out_->MoveTo(start.left);
  out_->LineTo(end.left);
  if (end.hasMiddle) {
    out_->LineTo(end.middle);
  }
  out_->LineTo(end.right);
  out_->LineTo(start.right);
  if (start.hasMiddle) {
    out_->LineTo(start.middle);
  }
  out_->Close();
}

void Stroker::PieceLine(Point from, Point to, const Way& way, std::int64_t length) noexcept {
  if (!pieceHasLine_) {
    // Hold the first line until the stroker knows how it begins. In a subpath
    // that closes, that is only at the subpath's end.
    pieceHasLine_ = true;
    first_ = {.to = to, .way = way, .length = length, .start = Edge(), .end = Edge()};
    return;
  }
  const Line& before = hasLast_ ? last_ : first_;
  Edge end;
  Edge start;
  Join(from, before, way, length, end, start);
  if (hasLast_) {
    Emit(last_.start, end);
  } else {
    first_.end = end;
  }
  hasLast_ = true;
  last_ = {.to = to, .way = way, .length = length, .start = start, .end = Edge()};
}

void Stroker::PieceEnd(bool closing) noexcept {
  if (!inPiece_) {
    return;
  }
  inPiece_ = false;
  if (!pieceHasLine_) {
    if (partHasSegment_) {
      // A dash or a subpath without length.
      Dot(pieceStart_, dashed_ ? segmentWay_ : Way());
    }
    return;
  }
  const Line& final = hasLast_ ? last_ : first_;
  if (closing) {
    Edge end;
    Edge start;
    Join(pieceStart_, final, first_.way, first_.length, end, start);
    if (hasLast_) {
      Emit(last_.start, end);
      Emit(start, first_.end);
    } else {
      Emit(start, end);
    }
    return;
  }
  const Edge start = Square(pieceStart_, first_.way);
  if (hasLast_) {
    Emit(start, first_.end);
    Emit(last_.start, Square(last_.to, last_.way));
  } else {
    Emit(start, Square(first_.to, first_.way));
  }
  Cap(pieceStart_, {.x = -first_.way.x, .y = -first_.way.y});
  Cap(final.to, final.way);
}

// On the inner side of the corner, the two lines' pieces end on the line that
// bisects the corner. On the outer side they end square, and the corner's own
// piece fills the space between them as `join` specifies. Join() emits that
// piece's points in the order that gives it the same winding as the others.
void Stroker::Join(Point at, const Line& before, const Way& after, std::int64_t afterLength, Edge& end,
                   Edge& start) noexcept {
  const Way& way = before.way;
  const std::int64_t cross = ShiftDown((way.x * after.y) - (way.y * after.x), kWayBits);
  const std::int64_t dot = ShiftDown((way.x * after.x) + (way.y * after.y), kWayBits);
  if (cross == 0) {
    // The outline goes straight on or straight back. A round join at a turn
    // straight back is half a circle, with any kind of cap. A miter there
    // exceeds any limit, and a bevel has no area.
    end = Square(at, way);
    start = Square(at, after);
    if (dot < 0 && style_.join == StrokeJoin::kRound) {
      RoundEnd(at, way);
    }
    return;
  }
  // The outer side of the corner, where the sides of the two lines diverge:
  // their left side if `side` is 1, and their right side if it is -1.
  const std::int64_t side = cross < 0 ? 1 : -1;
  const std::int64_t beforeX = side * -way.y;
  const std::int64_t beforeY = side * way.x;
  const std::int64_t afterX = side * -after.y;
  const std::int64_t afterY = side * after.x;
  const Point one = Off(at, beforeX, beforeY);
  const Point other = Off(at, afterX, afterY);
  // `room` is 1 + cos(turn), in 2^30ths. The sides of the two lines meet on the
  // bisecting line, at (sum of the directions to the two sides) / (1 +
  // cos(turn)) half-widths from the corner. On the inner side, that point is
  // tan(turn / 2) half-widths back along each line, which is |cross| / (1 +
  // cos(turn)). That distance must be at most half the length of the shorter
  // line.
  const std::int64_t room = kWayOne + dot;
  const std::int64_t shortest = std::min<std::int64_t>({before.length, afterLength, 4294967296}) / 2;
  if (room > 0 && half_ * Size(cross) <= shortest * room) {
    const Point inner = {.x = Clamp32(at.x - (((beforeX + afterX) * half_) / room), clamped_),
                         .y = Clamp32(at.y - (((beforeY + afterY) * half_) / room), clamped_)};
    const bool left = side > 0;  // The outer side is the left.
    end = {.left = left ? one : inner, .right = left ? inner : one, .middle = at, .hasMiddle = true};
    start = {.left = left ? other : inner, .right = left ? inner : other, .middle = at, .hasMiddle = true};
  } else {
    end = Square(at, way);
    start = Square(at, after);
  }

  const bool ahead = cross < 0;  // Whether `one` precedes `other` around the corner's piece.
  out_->MoveTo(at);
  out_->LineTo(ahead ? one : other);
  switch (style_.join) {
    case StrokeJoin::kBevel:
      break;
    case StrokeJoin::kMiter: {
      // The tip of the miter is 1 / cos(turn / 2) half-widths from the corner.
      // That is within the limit if (1 + cos(turn)) times the square of the
      // limit is at least two. `room` is in 2^30ths, and the limit in 4,096ths.
      const std::int64_t limit = style_.miterLimit;
      constexpr std::int64_t kTwo = 36028797018963968;  // Two, in 2^30ths times 4,096ths squared: 2^55.
      const std::int64_t least = (kTwo + (limit * limit) - 1) / (limit * limit);
      if (room > 0 && room >= least) {
        const std::int64_t tipX = ((beforeX + afterX) * half_) / room;
        const std::int64_t tipY = ((beforeY + afterY) * half_) / room;
        out_->LineTo({.x = Clamp32(at.x + tipX, clamped_), .y = Clamp32(at.y + tipY, clamped_)});
      }
      break;
    }
    case StrokeJoin::kRound: {
      const Angle turn = AngleOf(static_cast<std::int32_t>(Size(cross)), static_cast<std::int32_t>(dot));
      constexpr Angle kStep = kHalfTurn / (kRoundSteps / 2);
      const std::uint32_t steps = std::max<std::uint32_t>(1, (turn / kStep) + (turn % kStep != 0 ? 1 : 0));
      if (ahead) {
        Arc(at, {.x = beforeX, .y = beforeY}, turn, steps);
      } else {
        Arc(at, {.x = afterX, .y = afterY}, turn, steps);
      }
      break;
    }
  }
  out_->LineTo(ahead ? other : one);
  out_->Close();
}

void Stroker::Cap(Point at, const Way& way) noexcept {
  const std::int64_t leftX = -way.y;
  const std::int64_t leftY = way.x;
  switch (style_.cap) {
    case StrokeCap::kButt:
      return;
    case StrokeCap::kSquare:
      out_->MoveTo(Off(at, leftX, leftY));
      out_->LineTo(Off(at, leftX + way.x, leftY + way.y));
      out_->LineTo(Off(at, way.x - leftX, way.y - leftY));
      out_->LineTo(Off(at, -leftX, -leftY));
      break;
    case StrokeCap::kRound:
      RoundEnd(at, way);
      return;
  }
  out_->Close();
}

void Stroker::RoundEnd(Point at, const Way& way) noexcept {
  const std::int64_t leftX = -way.y;
  const std::int64_t leftY = way.x;
  out_->MoveTo(Off(at, leftX, leftY));
  Arc(at, {.x = leftX, .y = leftY}, kHalfTurn, kRoundSteps / 2);
  out_->LineTo(Off(at, -leftX, -leftY));
  out_->Close();
}

void Stroker::Dot(Point at, const Way& way) noexcept {
  const std::int64_t leftX = -way.y;
  const std::int64_t leftY = way.x;
  switch (style_.cap) {
    case StrokeCap::kButt:
      return;
    case StrokeCap::kSquare:
      out_->MoveTo(Off(at, leftX - way.x, leftY - way.y));
      out_->LineTo(Off(at, leftX + way.x, leftY + way.y));
      out_->LineTo(Off(at, way.x - leftX, way.y - leftY));
      out_->LineTo(Off(at, -leftX - way.x, -leftY - way.y));
      break;
    case StrokeCap::kRound:
      out_->MoveTo(Off(at, leftX, leftY));
      Arc(at, {.x = leftX, .y = leftY}, kHalfTurn, kRoundSteps / 2);
      out_->LineTo(Off(at, -leftX, -leftY));
      Arc(at, {.x = -leftX, .y = -leftY}, kHalfTurn, kRoundSteps / 2);
      break;
  }
  out_->Close();
}

Point Stroker::Off(Point at, std::int64_t x, std::int64_t y) noexcept {
  return {.x = Clamp32(at.x + ShiftDown(x * half_, kWayBits), clamped_),
          .y = Clamp32(at.y + ShiftDown(y * half_, kWayBits), clamped_)};
}

void Stroker::Arc(Point at, const Way& from, Angle turn, std::uint32_t steps) noexcept {
  for (std::uint32_t step = 1; step < steps; ++step) {
    const auto angle = static_cast<Angle>((std::uint64_t{turn} * step) / steps);
    const SinCos sc = SinCosOf(angle);
    // Every round edge rotates from x toward -y.
    const std::int64_t x = ShiftDown((from.x * sc.cos) + (from.y * sc.sin), kUnitBits);
    const std::int64_t y = ShiftDown((from.y * sc.cos) - (from.x * sc.sin), kUnitBits);
    out_->LineTo(Off(at, x, y));
  }
}

}  // namespace bn::draw
