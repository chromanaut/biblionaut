#include "draw/outline.h"

#include <algorithm>
#include <cstddef>

namespace bn::draw {

namespace {

constexpr std::uint8_t kOn = 0;
constexpr std::uint8_t kSecond = 1;  // A quadratic control point.
constexpr std::uint8_t kThird = 2;   // A cubic control point.
constexpr std::size_t kMostNumberBytes = 3;

// The position in an outline: the next byte, and the last point, in units.
struct Cursor {
  std::size_t at = 0;
  std::int32_t x = 0;
  std::int32_t y = 0;
};

// Reads the number at the cursor. Returns false if the bytes end inside it, or
// if it is longer than kMostNumberBytes.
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

// Returns the signed number that a folded number represents.
constexpr std::int32_t Unfolded(std::uint32_t folded) noexcept {
  const auto half = static_cast<std::int32_t>(folded / 2U);
  return (folded & 1U) == 0 ? half : -half - 1;
}

// Reads the point at the cursor, and its kind.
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

// Returns the point halfway between two points. The result is exact, because
// both are whole units.
constexpr Point Middle(Point a, Point b) noexcept { return {(a.x + b.x) / 2, (a.y + b.y) / 2}; }

// Reads the number of points of the contour at the cursor, after `sofar` points
// in earlier contours. Returns false if the remaining bytes cannot hold that
// many points, or if the outline would have more than kMostPoints.
bool ReadCount(std::span<const std::uint8_t> bytes, Cursor& cursor, std::uint32_t sofar,
               std::uint32_t& count) noexcept {
  return ReadNumber(bytes, cursor, count) && count <= (bytes.size() - cursor.at) / 2 &&
         count <= OutlineReader::kMostPoints - sofar;
}

// Passes the contour of `count` points at the cursor to the sink, and moves the
// cursor past it.
bool TellContour(std::span<const std::uint8_t> bytes, Cursor& cursor, std::uint32_t count, PathSink& sink) noexcept {
  // The first pass checks the points, and finds the first and the last, which
  // determine where the contour begins.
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
  // The second pass calls the sink. The contour begins at its first point if
  // that point is on the curve, or else at its last point if that is on the
  // curve. If neither is, the contour begins halfway between them.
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
  // ReadPoint() cannot fail here, because the first pass read the same points.
  while (left > 0) {
    (void)ReadPoint(bytes, walk, kind);
    --left;
    if (kind == kOn) {
      sink.LineTo(PointOf(walk));
      continue;
    }
    if (kind == kSecond) {
      // Each quadratic control point makes one curve. The curve ends at the
      // next point if that is on the curve, halfway to the next point if that
      // is a quadratic control point, or at the contour's start.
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
    // A cubic curve needs a second control point, and ends at the point after
    // that, or at the contour's start.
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
