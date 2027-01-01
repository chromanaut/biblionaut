#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "draw/fixed.h"
#include "draw/flatten.h"
#include "draw/svg_path.h"

namespace bn::draw {

// The shape of a stroke's corners, and the shape of its ends.
enum class StrokeJoin : std::uint8_t { kMiter, kRound, kBevel };
enum class StrokeCap : std::uint8_t { kButt, kRound, kSquare };

// The appearance of a stroke, in the units of its outline.
struct StrokeStyle {
  static constexpr std::size_t kMostDashes = 8;

  Fixed width = kFixedOne;
  StrokeJoin join = StrokeJoin::kMiter;
  StrokeCap cap = StrokeCap::kButt;
  // The largest distance of a miter's tip from the corner, in half-widths of
  // the stroke (`stroke-miterlimit`). The stroker draws a bevel beyond that. A
  // limit below 1 counts as 1.
  Fixed miterLimit = 4 * kFixedOne;
  // The lengths of the dashes and of the gaps between them, alternately. The
  // pattern repeats. If the number of lengths is odd, the stroker uses the list
  // twice, as SVG specifies. The stroke is solid if there are no lengths, if
  // one is negative, or if all are 0. Each subpath of the outline begins
  // `dashOffset` into the pattern.
  std::array<Fixed, kMostDashes> dashes{};
  std::uint8_t dashCount = 0;
  Fixed dashOffset = 0;

  friend bool operator==(const StrokeStyle&, const StrokeStyle&) = default;
};

// Converts the lines of an outline into the outline of a stroke along it, which
// the caller fills with the nonzero rule. docs/svg.md explains the design.
//
// Call Begin(), pass the outline, and call Finish(). The stroker is a LineSink,
// so a PathFlattener with the identity matrix can pass it the outline in the
// outline's own coordinates. Begin()'s `out` is usually a PathFlattener with
// the outline's matrix. So the matrix also scales the stroke, as SVG specifies.
//
// The stroker makes a closed piece for each line, each corner, and each open
// end. A subpath without length becomes a dot, if the caps are round or square.
// All pieces wind the same way, so the nonzero rule fills overlapping pieces as
// one shape. At a corner that is too sharp for the length of its lines, two
// pieces overlap on the inner side, and the pixels along the edge there can
// come out too dark (Filler explains why).
//
// The stroker keeps only a few lines of the outline. A line makes at most
// kMostLinesPerLine lines, and the end of a dash or a subpath at most
// kMostLinesPerEnd. After kMostDashesPerOutline dashes, the rest of the stroke
// is solid, and DashesCut() returns true. Used by one task.
class Stroker final : public LineSink {
 public:
  static constexpr std::uint32_t kMostDashesPerOutline = 4096;
  // The number of sides of a whole turn of a round corner, end, or dot.
  static constexpr std::uint32_t kRoundSteps = 64;
  // Bounds on the lines that the stroker emits. A line's piece has at most six
  // sides. A corner's has half a turn of round edge, and the two lines to the
  // corner point. A round end has half a turn, and the line across it.
  //
  // A line passed to the stroker emits the previous line's piece and the corner
  // between the two lines. The end of a dash emits at most the pieces of its
  // first and last lines and two ends. The end of a subpath emits at most the
  // same, plus the piece and the end that begin the subpath's first dash. In a
  // closed subpath, a corner can replace two of the ends.
  static constexpr std::uint32_t kMostLinesPerPiece = 6;
  static constexpr std::uint32_t kMostLinesPerJoin = (kRoundSteps / 2) + 2;
  static constexpr std::uint32_t kMostLinesPerCap = (kRoundSteps / 2) + 1;
  static constexpr std::uint32_t kMostLinesPerLine = kMostLinesPerPiece + kMostLinesPerJoin;
  static constexpr std::uint32_t kMostLinesPerEnd = (3 * kMostLinesPerPiece) + (3 * kMostLinesPerCap);

  // Lets the caller pause between dashes. If you pass a Progress to Begin(),
  // call Continue() until it returns false before you pass another line or call
  // Finish().
  struct Progress {
    Point from;
    Point to;
    std::int64_t length = 0;
    std::int64_t at = 0;
    bool closing = false;
  };
  [[nodiscard]] bool Continue() noexcept;

  // Begins a stroke. The stroker passes its pieces to `out` as closed outlines.
  // `out` and `progress` must outlast the stroke.
  void Begin(PathSink& out, const StrokeStyle& style, Progress* progress = nullptr) noexcept;
  // Ends the stroke, and draws the ends of the current subpath if it is open.
  // Call it once the outline is complete.
  void Finish() noexcept;
  // Returns whether the outline needed more than kMostDashesPerOutline dashes.
  bool DashesCut() const noexcept { return dashesCut_; }
  // Returns whether a point of the stroke was beyond the range of a position,
  // so that the stroker clamped it.
  bool Clamped() const noexcept { return clamped_; }

  void MoveTo(Point to) noexcept override;
  void LineTo(Point to) noexcept override;
  void Close() noexcept override;

 private:
  // A direction along the outline: a unit vector, in 2^30ths.
  struct Way {
    std::int64_t x = kUnitOne;
    std::int64_t y = 0;
  };
  // The start or the end of a line's piece: an edge from the piece's left side
  // to its right side, through `middle` if `hasMiddle` is set.
  struct Edge {
    Point left;
    Point right;
    Point middle;
    bool hasMiddle = false;
  };
  // A line of the current piece that the stroker has not emitted yet.
  struct Line {
    Point to;
    Way way;
    std::int64_t length = 0;
    Edge start;
    Edge end;
  };
  // The first line of the subpath's first dash, after that dash has ended.
  struct HeldStart {
    Way way;
    std::int64_t length = 0;
    Edge end;
  };

  void StartPart(Point at) noexcept;
  void Segment(Point to) noexcept;
  void EndClosedPart() noexcept;
  void DashStep(Progress& part) noexcept;
  // In the names of these functions, a piece is a dash, or a whole subpath if
  // there are no dashes.
  void PieceBegin(Point at) noexcept;
  void PieceLine(Point from, Point to, const Way& way, std::int64_t length) noexcept;
  void PieceEnd(bool closing) noexcept;
  // Ends a dash where the pattern ends it. If the subpath began with this dash,
  // holds the dash's first line in `heldStart_`.
  void DashEnd() noexcept;
  // Both emit the held line. EmitHeldStart() gives the line an end, and does
  // nothing if no line is held. JoinHeldStart() joins the line with a corner to
  // the dash at the subpath's end.
  void EmitHeldStart() noexcept;
  void JoinHeldStart() noexcept;
  // Emits the piece of the corner at `at`, between `before` and the line that
  // leaves in the direction `after`. Sets how the first line's piece ends, and
  // how the second line's begins.
  void Join(Point at, const Line& before, const Way& after, std::int64_t afterLength, Edge& end, Edge& start) noexcept;
  void Cap(Point at, const Way& way) noexcept;
  // Emits half a circle at `at`, on the side that `way` points to: a round cap,
  // or a round join where the outline turns straight back.
  void RoundEnd(Point at, const Way& way) noexcept;
  void Dot(Point at, const Way& way) noexcept;
  Edge Square(Point at, const Way& way) noexcept;
  void Emit(const Edge& start, const Edge& end) noexcept;
  // Returns `at` moved by (x, y), which are in half-widths of the stroke, in
  // 2^30ths.
  Point Off(Point at, std::int64_t x, std::int64_t y) noexcept;
  // Emits the points of an arc around `at`, without its two ends. The arc
  // begins a half-width from `at` in the direction `from`, and rotates by
  // `turn` from x toward -y, in `steps` equal steps.
  void Arc(Point at, const Way& from, Angle turn, std::uint32_t steps) noexcept;

  Progress* progress_ = nullptr;
  PathSink* out_ = nullptr;
  StrokeStyle style_;
  Fixed half_ = 0;
  bool clamped_ = false;

  // The dash pattern. `dashTotal_` is its number of lengths, which is twice
  // `dashCount` if that is odd, and `dashCycle_` is their sum. `dashIndex_` is
  // the index of the current length, `dashLeft_` is the part of that length
  // that remains, and `dashOn_` is whether the length is a dash.
  bool dashed_ = false;
  std::uint8_t dashTotal_ = 0;
  std::int64_t dashCycle_ = 0;
  std::uint8_t dashIndex_ = 0;
  std::int64_t dashLeft_ = 0;
  bool dashOn_ = true;
  std::uint32_t dashesBegun_ = 0;
  bool dashesCut_ = false;
  Way segmentWay_;  // The direction of the line that the stroker is dividing into dashes.

  // The current subpath of the outline.
  bool inPart_ = false;
  bool partHasSegment_ = false;  // Whether the subpath has a line, even one without length, or a Close().
  Point partStart_;
  Point current_;

  // The current piece.
  bool inPiece_ = false;
  bool pieceFromStart_ = false;  // Whether the piece begins at the subpath's start.
  bool pieceHasLine_ = false;
  bool hasLast_ = false;
  bool startHeld_ = false;  // Whether `heldStart_` holds the first line of the subpath's first dash.
  Point pieceStart_;
  Line first_;
  Line last_;
  HeldStart heldStart_;
};

}  // namespace bn::draw
