#include "draw/outline.h"

#include <algorithm>

namespace bn::draw {

namespace {

constexpr std::uint8_t kOn = 0;
constexpr std::uint8_t kSecond = 1;  // A point a curve of the second degree is pulled towards.
constexpr std::uint8_t kThird = 2;   // One of the two a curve of the third degree is.
constexpr std::size_t kMostNumberBytes = 3;

// Where a reading of an outline stands: how many of its bytes are read, and
// the point last read, in units.
struct Cursor {
  std::size_t at = 0;
  std::int32_t x = 0;
  std::int32_t y = 0;
};

// The number at the cursor. False if the bytes end inside it, or it has
// more bytes than a number may.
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

// A folded number as it was: one that is even is half itself, and one that
// is odd is less than nothing by half of one more than itself.
constexpr std::int32_t Unfolded(std::uint32_t folded) noexcept {
  const auto half = static_cast<std::int32_t>(folded / 2U);
  return (folded & 1U) == 0 ? half : -half - 1;
}

// The point at the cursor, which is moved to it, and what kind it is.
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
  // A number is 21 bits at the most, so neither sum can be past what 32
  // bits hold.
  cursor.x = std::clamp(cursor.x + Unfolded(across / 4U), -OutlineReader::kMostUnit, OutlineReader::kMostUnit);
  cursor.y = std::clamp(cursor.y + Unfolded(up), -OutlineReader::kMostUnit, OutlineReader::kMostUnit);
  return true;
}

constexpr Point PointOf(const Cursor& cursor) noexcept { return {cursor.x * kFixedOne, cursor.y * kFixedOne}; }

// Half way between two points. They are whole units, so their halves are
// exact.
constexpr Point Middle(Point a, Point b) noexcept { return {(a.x + b.x) / 2, (a.y + b.y) / 2}; }

// How many points the contour at the cursor has. False if the bytes end,
// or it says more than there are bytes left for, each point being two at
// the least, or more than an outline may have with `sofar` before it.
bool ReadCount(std::span<const std::uint8_t> bytes, Cursor& cursor, std::uint32_t sofar,
               std::uint32_t& count) noexcept {
  return ReadNumber(bytes, cursor, count) && count <= (bytes.size() - cursor.at) / 2 &&
         count <= OutlineReader::kMostPoints - sofar;
}

// Tells the sink the contour of `count` points at the cursor, and leaves
// the cursor after it.
bool TellContour(std::span<const std::uint8_t> bytes, Cursor& cursor, std::uint32_t count, PathSink& sink) noexcept {
  // Once through for its first point and its last, which say where it
  // begins.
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
  // And again for its lines and curves. It begins at its first point if
  // that is on the outline; otherwise at its last, if that is, which is
  // then not gone through again; and otherwise half way between the two.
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
      // One curve for each such point, to the point on the outline after
      // it, to half way to the next of its kind, or to where the contour
      // began.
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
    // A curve of the third degree: this point, another of its kind, and
    // the point on the outline it ends at, or where the contour began.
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
  // A contour is a byte at the least, the count of its points.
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
