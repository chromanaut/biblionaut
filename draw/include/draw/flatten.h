#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "draw/fixed.h"
#include "draw/svg_path.h"

namespace bn::draw {

// Receives an outline that has been flattened into straight line segments, in
// pixels.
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

// Flattens an outline in a drawing's own coordinates, including its curves,
// into straight line segments in pixels.
//
// It is a PathSink, so an SvgPathReader can pass a path to it. It transforms
// each point by `matrix`, and divides each curve into as many line segments as
// it needs for none of them to lie further from the curve than `tolerance`. A
// flat curve needs few segments and a tight one many, up to 1,024.
//
// It stores none of the outline: it passes each segment to the LineSink as it
// makes it. The object is 128 bytes on the device, and flattening a curve uses
// about half a kilobyte of stack.
//
// It first converts an arc into curves in the drawing's coordinates, each at
// most an eighth of a turn and less on an ellipse thousands of pixels across,
// so that the arc comes out correct whatever `matrix` does to it. It follows
// what SVG specifies for an arc that cannot be drawn as written: it lengthens
// radii too short to reach the end point until they are just long enough, and
// draws an arc with a zero radius as a line. It draws an arc so shallow that it
// stays within the tolerance of a straight line as that line, which keeps a
// radius of any size from causing trouble.
//
// The cost of each call is bounded, whatever the numbers in it: a line becomes
// one line segment, a curve at most kMostLinesPerCurve, and an arc at most
// kMostLinesPerArc.
class PathFlattener final : public PathSink {
 public:
  // A quarter of a pixel.
  static constexpr Fixed kDefaultTolerance = 1024;

  // The most line segments that a curve becomes: the flattener halves it at
  // most ten times. And the most that an arc becomes, which is at most
  // thirty-two curves: a whole turn, in the smallest pieces that the flattener
  // ever divides an arc into.
  static constexpr std::uint32_t kMostLinesPerCurve = 1024;
  static constexpr std::uint32_t kMostLinesPerArc = 32768;

  PathFlattener(LineSink& sink, const Matrix& matrix, Fixed tolerance = kDefaultTolerance) noexcept;

  void MoveTo(Point to) noexcept override;
  void LineTo(Point to) noexcept override;
  void QuadTo(Point control, Point to) noexcept override;
  void CubicTo(Point control1, Point control2, Point to) noexcept override;
  void ArcTo(Fixed radiusX, Fixed radiusY, Angle turn, bool largeArc, bool sweep, Point to) noexcept override;
  void Close() noexcept override;

  // Whether a point came out further away than a position can be, and was
  // clamped to the limit.
  bool Clamped() const noexcept { return clamped_; }
  // Line segments passed to the sink so far.
  std::uint32_t Lines() const noexcept { return lines_; }

  // The bounding box of every point it has received, before it transforms them
  // to pixels: the ends of lines, curves and arcs, and a curve's control
  // points, which contain the curve. HasBounds() is false if it has received
  // none. The box is the same whatever part of the picture KeepTo() sets.
  bool HasBounds() const noexcept { return hasBounds_; }
  Point BoundsFrom() const noexcept { return boundsFrom_; }
  Point BoundsTo() const noexcept { return boundsTo_; }

  // Sets the part of the picture that the caller needs line segments for: the
  // pixels from `topLeft` to `bottomRight`. The flattener then passes a curve
  // that lies wholly above that part, below it or to one side of it as one line
  // segment, from its start to its end, without dividing it. That changes
  // nothing in what a filled shape covers within the part, because a segment
  // that lies outside the part counts only through its start and end, and it
  // saves dividing every curve that is not in the strip being drawn. The
  // flattener divides an arc wherever the arc lies.
  void KeepTo(Point topLeft, Point bottomRight) noexcept;

 private:
  // The remaining halves of a curve, in the order in which they will be
  // taken off the stack. Quadratics use the first three points.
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
  // One group of commands for a caller that needs to yield between lines.
  // After passing up to kCommands, call Step until it returns false. A curve
  // keeps its remaining halves and an arc its remaining cubics between calls.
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
    // Room for an arc to expand in front of the commands that follow it.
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
  // Whether a curve with these points, which contain the curve, lies wholly to
  // one side of the part of the picture that KeepTo() set.
  bool Outside(Point a, Point b, Point c, Point d) const noexcept;

  LineSink* sink_;
  Matrix matrix_;
  Coefficient largestScale_;
  Fixed tolerance_;
  std::uint64_t flatness_;  // Sixteen times the square of the tolerance.
  bool clamped_ = false;
  bool kept_ = false;  // KeepTo() has set the part that is needed,
  Point keptFrom_;     // from here
  Point keptTo_;       // to here.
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
