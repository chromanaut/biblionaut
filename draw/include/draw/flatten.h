#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "draw/fixed.h"
#include "draw/svg_path.h"

namespace bn::draw {

// Receives an outline as straight line segments, in pixels.
class LineSink {
 public:
  // Begins a new subpath of the outline at `to`.
  virtual void MoveTo(Point to) noexcept = 0;
  virtual void LineTo(Point to) noexcept = 0;
  // Draws a line back to the start of this subpath, and ends the subpath.
  virtual void Close() noexcept = 0;

 protected:
  ~LineSink() = default;  // Never destroyed through the interface.
};

// Flattens an outline into straight line segments. It is a PathSink, so an
// SvgPathReader can pass a path to it. docs/svg.md explains the design.
//
// The flattener transforms each point by `matrix`, from the drawing's
// coordinates to pixels. It divides a curve until no segment is further from
// the curve than `tolerance`, in pixels, or until the curve has
// kMostLinesPerCurve segments. It passes each segment to the LineSink
// immediately, and stores none. `sink` must outlast the flattener.
//
// The flattener draws an arc as SVG defines it. If the radii are too short to
// reach the end point, it lengthens them until they just reach. It draws a line
// if a radius is zero, or if the arc is within the tolerance of a line, so a
// radius may have any size.
//
// Each call makes a bounded number of segments: one for a line, at most
// kMostLinesPerCurve for a curve, and at most kMostLinesPerArc for an arc.
// Flattening a curve uses about half a kilobyte of stack.
class PathFlattener final : public PathSink {
 public:
  // A quarter of a pixel.
  static constexpr Fixed kDefaultTolerance = 1024;

  // The largest number of segments for a curve, and for an arc. The flattener
  // halves a curve at most ten times, and divides an arc into at most
  // thirty-two curves.
  static constexpr std::uint32_t kMostLinesPerCurve = 1024;
  static constexpr std::uint32_t kMostLinesPerArc = 32768;

  PathFlattener(LineSink& sink, const Matrix& matrix, Fixed tolerance = kDefaultTolerance) noexcept;

  void MoveTo(Point to) noexcept override;
  void LineTo(Point to) noexcept override;
  void QuadTo(Point control, Point to) noexcept override;
  void CubicTo(Point control1, Point control2, Point to) noexcept override;
  void ArcTo(Fixed radiusX, Fixed radiusY, Angle turn, bool largeArc, bool sweep, Point to) noexcept override;
  void Close() noexcept override;

  // Returns whether a point was beyond the range of a position, so that the
  // flattener clamped it.
  bool Clamped() const noexcept { return clamped_; }
  // Returns how many segments the flattener has passed to the sink.
  std::uint32_t Lines() const noexcept { return lines_; }

  // The box around the points that the flattener has received, in the drawing's
  // coordinates. It contains the whole outline, and can be larger, because it
  // includes the control points of curves, and of the curves that replace an
  // arc. KeepTo() does not change it. HasBounds() returns false before the
  // first point.
  bool HasBounds() const noexcept { return hasBounds_; }
  Point BoundsFrom() const noexcept { return boundsFrom_; }
  Point BoundsTo() const noexcept { return boundsTo_; }

  // Sets the part of the picture that the caller needs, from `topLeft` to
  // `bottomRight`, in pixels. If a curve and its control points are wholly
  // above, below, or to one side of that part, the flattener passes the curve
  // as a single segment. That saves time when the caller draws a strip. A
  // filled shape still covers the same area within the part, because only the
  // two ends of a segment outside the part affect that area. The flattener
  // always divides an arc into curves, and then applies this to each curve.
  void KeepTo(Point topLeft, Point bottomRight) noexcept;

 private:
  // The pieces of a curve that CurveStep() has not examined yet. The next piece
  // is the last one in `waiting`. A quadratic curve uses the first three
  // points.
  struct Curve {
    struct Piece {
      Point p0;
      Point p1;
      Point p2;
      Point p3{};
      std::uint8_t depth = 0;
    };
    std::array<Piece, 11> waiting;
    std::size_t count = 0;
    bool cubic = false;
  };

 public:
  // Holds a group of commands for a caller that must pause between segments.
  // Pass it at most kCommands commands, and then call Step() until it returns
  // false. Each call handles one command or one piece of a curve. Between
  // calls, this object holds the remaining commands and pieces.
  class Steps final : public PathSink {
   public:
    static constexpr std::size_t kCommands = 40;
    void MoveTo(Point to) noexcept override;
    void LineTo(Point to) noexcept override;
    void QuadTo(Point control, Point to) noexcept override;
    void CubicTo(Point control1, Point control2, Point to) noexcept override;
    void ArcTo(Fixed radiusX, Fixed radiusY, Angle turn, bool largeArc, bool sweep, Point to) noexcept override;
    void Close() noexcept override;
    [[nodiscard]] bool Step(PathFlattener& out) noexcept;
    void Reset() noexcept;
    bool Overflowed() const noexcept { return overflow_; }

   private:
    enum class Kind : std::uint8_t { kMove, kLine, kQuad, kCubic, kArc, kClose };
    struct Command {
      Kind kind = Kind::kMove;
      bool large = false;
      bool sweep = false;
      Point a{};
      Point b{};
      Point to{};
      Angle turn = 0;
    };
    void Push(const Command& command) noexcept;
    // Step() replaces an arc with its curves, so the array also has room for
    // the curves of one arc.
    std::array<Command, kCommands + kMostLinesPerArc / kMostLinesPerCurve> commands_;
    std::size_t count_ = 0;
    bool reversed_ = false;
    bool overflow_ = false;
    Curve curve_;
  };

 private:
  void BeginQuad(Curve& curve, Point control, Point to) noexcept;
  void BeginCubic(Curve& curve, Point control1, Point control2, Point to) noexcept;
  void CurveStep(Curve& curve) noexcept;
  void Arc(PathSink& curves, Fixed radiusX, Fixed radiusY, Angle turn, bool largeArc, bool sweep, Point to) noexcept;
  Point InPixels(Point point) noexcept;
  void Bound(Point point) noexcept;
  void Line(Point to) noexcept;
  bool NearlyStraight(Fixed halfX, Fixed halfY, Fixed radiusX, Fixed radiusY) const noexcept;
  // Returns whether a curve is wholly to one side of the part that KeepTo()
  // set. The points are the curve's ends and its control points.
  bool Outside(Point a, Point b, Point c, Point d) const noexcept;

  LineSink* sink_;
  Matrix matrix_;
  Coefficient largestScale_;
  Fixed tolerance_;
  std::uint64_t flatness_;  // Sixteen times the square of the tolerance.
  bool clamped_ = false;
  bool kept_ = false;  // Whether KeepTo() has set a part of the picture.
  Point keptFrom_;     // The top left corner of that part.
  Point keptTo_;       // The bottom right corner of that part.
  std::uint32_t lines_ = 0;
  bool hasBounds_ = false;
  Point boundsFrom_;
  Point boundsTo_;
  // The outline's current point and the start of the current subpath, in the
  // drawing's coordinates and in pixels.
  Point current_;
  Point start_;
  Point currentPixels_;
  Point startPixels_;
};

}  // namespace bn::draw
