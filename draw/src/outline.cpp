#include "draw/outline.h"

#include <algorithm>
#include <cstddef>

namespace bn::draw {

namespace {

constexpr std::uint8_t kOn = 0;
constexpr std::uint8_t kSecond = 1;  // A quadratic control point.
constexpr std::uint8_t kThird = 2;   // One of a cubic curve's two control points.
constexpr std::size_t kMostNumberBytes = 3;

// The position of a read through an outline: how many of its bytes have been
// read, and the last point read, in units.
struct Cursor {
  std::size_t at = 0;
  std::int32_t x = 0;
  std::int32_t y = 0;
};

// Reads the number at the cursor. False if the bytes end inside it, or if it
// has more bytes than a number may have.
bool ReadNumber(std::span<const std::uint8_t> bytes, Cursor& cursor, std::uint32_t& number) noexcept {
  number = 0;
  for (std::size_t i = 0; i < kMostNumberBytes; ++i) {
    if (cursor.at >= bytes.size()) {
      return false;
    }
    const std::uint32_t byte = bytes[cursor.at];
    ++cursor.at;
    number |= (byte & 0x7FU) << (7U * static_cast<std::uint32_t>(i));
    if ((byte & 0x80U) == 0) {
      return true;
    }
  }
  return false;
}

// Undoes the folding of a number: an even number n becomes n / 2, and an odd
// number n becomes -(n + 1) / 2.
constexpr std::int32_t Unfolded(std::uint32_t folded) noexcept {
  const auto half = static_cast<std::int32_t>(folded / 2U);
  return (folded & 1U) == 0 ? half : -half - 1;
}

// Reads the point at the cursor and its kind, and moves the cursor's point to
// it.
bool ReadPoint(std::span<const std::uint8_t> bytes, Cursor& cursor, std::uint8_t& kind) noexcept {
  std::uint32_t across = 0;
  std::uint32_t up = 0;
  if (!ReadNumber(bytes, cursor, across) || !ReadNumber(bytes, cursor, up)) {
    return false;
  }
  kind = static_cast<std::uint8_t>(across & 3U);
  if (kind > kThird) {
    return false;
  }
  // A number has at most 21 bits, so neither sum can overflow 32 bits.
  cursor.x = std::clamp(cursor.x + Unfolded(across / 4U), -OutlineReader::kMostUnit, OutlineReader::kMostUnit);
  cursor.y = std::clamp(cursor.y + Unfolded(up), -OutlineReader::kMostUnit, OutlineReader::kMostUnit);
  return true;
}

constexpr Point PointOf(const Cursor& cursor) noexcept { return {cursor.x * kFixedOne, cursor.y * kFixedOne}; }

// The point halfway between two points. They are in whole units, so their
// halves are exact.
constexpr Point Middle(Point a, Point b) noexcept { return {(a.x + b.x) / 2, (a.y + b.y) / 2}; }

// Reads how many points the contour at the cursor has. False if the bytes end,
// if the count is more than the remaining bytes can hold at two or more bytes
// per point, or if it is more than an outline may have after the `sofar` points
// before it.
bool ReadCount(std::span<const std::uint8_t> bytes, Cursor& cursor, std::uint32_t sofar,
               std::uint32_t& count) noexcept {
  return ReadNumber(bytes, cursor, count) && count <= (bytes.size() - cursor.at) / 2 &&
         count <= OutlineReader::kMostPoints - sofar;
}

// Passes the contour of `count` points at the cursor to the sink, and leaves
// the cursor after the contour.
bool TellContour(std::span<const std::uint8_t> bytes, Cursor& cursor, std::uint32_t count, PathSink& sink) noexcept {
  // A first pass finds the contour's first and last points, which determine
  // where it begins.
  Cursor end = cursor;
  Point first;
  Point last;
  std::uint8_t firstKind = kOn;
  std::uint8_t lastKind = kOn;
  for (std::uint32_t i = 0; i < count; ++i) {
    if (!ReadPoint(bytes, end, lastKind)) {
      return false;
    }
    last = PointOf(end);
    if (i == 0) {
      first = last;
      firstKind = lastKind;
    }
  }
  if (firstKind == kThird) {
    return false;
  }
  // A second pass passes its lines and curves to the sink. The contour begins
  // at its first point if that point is on the curve; otherwise at its last
  // point if that one is on the curve, and the pass then skips the last point;
  // and otherwise halfway between the two.
  Cursor walk = cursor;
  std::uint32_t left = count;
  std::uint8_t kind = kOn;
  Point start = first;
  if (firstKind == kOn) {
    (void)ReadPoint(bytes, walk, kind);
    --left;
  } else if (lastKind == kOn) {
    start = last;
    --left;
  } else {
    start = Middle(first, last);
  }
  sink.MoveTo(start);
  // Each point was read once already, so reading it again cannot fail.
  while (left > 0) {
    (void)ReadPoint(bytes, walk, kind);
    --left;
    if (kind == kOn) {
      sink.LineTo(PointOf(walk));
      continue;
    }
    if (kind == kSecond) {
      // One curve for each quadratic control point: to the on-curve point after
      // it, to halfway to the next quadratic control point, or to the contour's
      // start.
      Point control = PointOf(walk);
      for (;;) {
        if (left == 0) {
          sink.QuadTo(control, start);
          break;
        }
        (void)ReadPoint(bytes, walk, kind);
        --left;
        if (kind == kOn) {
          sink.QuadTo(control, PointOf(walk));
          break;
        }
        if (kind != kSecond) {
          return false;
        }
        sink.QuadTo(control, Middle(control, PointOf(walk)));
        control = PointOf(walk);
      }
      continue;
    }
    // A cubic curve: this control point, a second cubic control point, and the
    // on-curve point where the curve ends, or the contour's start.
    const Point control1 = PointOf(walk);
    if (left == 0) {
      return false;
    }
    (void)ReadPoint(bytes, walk, kind);
    --left;
    if (kind != kThird) {
      return false;
    }
    const Point control2 = PointOf(walk);
    if (left == 0) {
      sink.CubicTo(control1, control2, start);
      break;
    }
    (void)ReadPoint(bytes, walk, kind);
    --left;
    if (kind != kOn) {
      return false;
    }
    sink.CubicTo(control1, control2, PointOf(walk));
  }
  sink.Close();
  cursor = end;
  return true;
}

}  // namespace

bool OutlineReader::Tell(std::span<const std::uint8_t> outline, PathSink& sink) noexcept {
  if (outline.empty()) {
    return true;
  }
  Cursor cursor;
  std::uint32_t contours = 0;
  // A contour occupies at least one byte, the count of its points.
  if (!ReadNumber(outline, cursor, contours) || contours > outline.size() - cursor.at) {
    return false;
  }
  std::uint32_t points = 0;
  for (std::uint32_t i = 0; i < contours; ++i) {
    std::uint32_t count = 0;
    if (!ReadCount(outline, cursor, points, count)) {
      return false;
    }
    points += count;
    if (count != 0 && !TellContour(outline, cursor, count, sink)) {
      return false;
    }
  }
  return true;
}

bool OutlineReader::Measure(std::span<const std::uint8_t> outline, OutlineBox& box, std::uint32_t& points) noexcept {
  box = OutlineBox{};
  points = 0;
  if (outline.empty()) {
    return true;
  }
  Cursor cursor;
  std::uint32_t contours = 0;
  if (!ReadNumber(outline, cursor, contours) || contours > outline.size() - cursor.at) {
    return false;
  }
  for (std::uint32_t i = 0; i < contours; ++i) {
    std::uint32_t count = 0;
    if (!ReadCount(outline, cursor, points, count)) {
      return false;
    }
    points += count;
    for (std::uint32_t point = 0; point < count; ++point) {
      std::uint8_t kind = kOn;
      if (!ReadPoint(outline, cursor, kind)) {
        return false;
      }
      if (!box.any) {
        box = OutlineBox{.any = true, .left = cursor.x, .bottom = cursor.y, .right = cursor.x, .top = cursor.y};
      }
      box.left = std::min(box.left, cursor.x);
      box.right = std::max(box.right, cursor.x);
      box.bottom = std::min(box.bottom, cursor.y);
      box.top = std::max(box.top, cursor.y);
    }
  }
  return true;
}

}  // namespace bn::draw
