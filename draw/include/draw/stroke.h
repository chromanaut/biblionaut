#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "draw/fixed.h"
#include "draw/flatten.h"
#include "draw/svg_path.h"

namespace bn::draw {

// How the corners of a stroke are drawn, and its open ends.
enum class StrokeJoin : std::uint8_t { kMiter, kRound, kBevel };
enum class StrokeCap : std::uint8_t { kButt, kRound, kSquare };

// A stroke's appearance, in the units of the outline that it follows.
struct StrokeStyle {
  static constexpr std::size_t kMostDashes = 8;

  Fixed width = kFixedOne;
  StrokeJoin join = StrokeJoin::kMiter;
  StrokeCap cap = StrokeCap::kButt;
  // How far a miter may reach from the corner, in widths of the stroke: beyond
  // that, the stroker bevels the corner. The stroker treats a limit below one
  // as one.
  Fixed miterLimit = 4 * kFixedOne;
  // The lengths of the dashes and of the gaps between them, in turn and
  // repeating; as SVG specifies, an odd number of lengths is repeated once to
  // make an even number. With no lengths, any negative length, or all lengths
  // 0, the stroke is solid. `dashOffset` is how far into the pattern each
  // subpath of the outline begins.
  std::array<Fixed, kMostDashes> dashes{};
  std::uint8_t dashCount = 0;
  Fixed dashOffset = 0;

  friend bool operator==(const StrokeStyle&, const StrokeStyle&) = default;
};

// Draws a line along an outline: turns the outline's lines into the outline of
// the stroke, which, filled by the nonzero rule, is the stroke.
//
// It is a LineSink, so a PathFlattener with no matrix can pass it an outline in
// the coordinates that the outline was written in. The stroker passes what it
// makes to a PathSink, a PathFlattener with the outline's matrix, which
// transforms it to pixels. So the stroke is as wide as SVG specifies in the
// outline's own coordinates, and a matrix that stretches one direction more
// than the other stretches the stroke with it.
//
// Each line becomes a piece as wide as the stroke; each corner between two
// lines, a piece that fills the corner's outer side as `join` specifies; each
// open end, a piece as `cap` specifies. Every piece winds the same way, so
// where pieces overlap their windings add up, and the nonzero rule fills them
// as one. A subpath of the outline that has no length is a dot, round or
// square, if the caps are. The stroker approximates a round corner or end by
// sides that each span at most a sixty-fourth of a turn: for a stroke 100
// pixels wide, they lie at most 0.06 of a pixel inside the circle. Where a
// closed subpath that has dashes ends within a dash and begins within one, the
// two are one dash, with a corner where the subpath begins and ends. (SVG 2's
// algorithm for a stroke's shape gives each an end there; the renderers that
// books are made with join them.)
//
// Where two lines meet, their pieces end along the line that bisects the
// corner, so that they share that edge and do not overlap, and the corner's own
// piece shares its edges with them. That matters because the filler counts a
// pixel twice where the edges of two overlapping pieces cross it (see Filler).
// Only where a corner is too sharp for the lines beside it, so that the
// bisecting line would reach past the middle of either line, do the pieces end
// square and overlap on the corner's inner side, and the pixels along that
// side's edge there come out darker than they should.
//
// It stores none of the outline except the current point, the start of the
// current subpath, the first and last lines of the current dash until it knows
// how they begin and end, and the first line of the subpath's first dash until
// the subpath ends. One line passed to it becomes at most kMostLinesPerLine lines, and
// the end of a subpath or of a dash at most kMostLinesPerEnd. It begins at most
// kMostDashesPerOutline dashes between one Begin() and the next: beyond that,
// the stroke is solid, and DashesCut() reports it, so that no pattern can make
// one outline take endless work. Used by one task.
class Stroker final : public LineSink {
 public:
  static constexpr std::uint32_t kMostDashesPerOutline = 4096;
  // How many sides the stroker divides a whole turn of a round corner, end or
  // dot into.
  static constexpr std::uint32_t kRoundSteps = 64;
  // A line's piece has at most six sides; a corner, half a turn of round edge,
  // its two ends and the corner point itself; a round end, half a turn and the
  // line across. A line passed to the stroker emits the piece of the previous
  // line and the corner between them. The end of a dash emits the pieces of
  // its first and last lines and two ends, or a dot. The end of a subpath emits
  // that, and the piece and the end that the subpath's first dash begins with;
  // or, in place of two of the ends, the corner that closes it.
  static constexpr std::uint32_t kMostLinesPerPiece = 6;
  static constexpr std::uint32_t kMostLinesPerJoin = (kRoundSteps / 2) + 2;
  static constexpr std::uint32_t kMostLinesPerCap = (kRoundSteps / 2) + 1;
  static constexpr std::uint32_t kMostLinesPerLine = kMostLinesPerPiece + kMostLinesPerJoin;
  static constexpr std::uint32_t kMostLinesPerEnd = (3 * kMostLinesPerPiece) + (3 * kMostLinesPerCap);

  // Supply this to pause at dash boundaries. Call Continue() until it
  // returns false before giving the stroker another line or finishing it.
  struct Progress {
    Point from;
    Point to;
    std::int64_t length = 0;
    std::int64_t at = 0;
    bool closing = false;
  };
  [[nodiscard]] bool Continue() noexcept;

  // Begins a stroke. The stroker passes what it makes to `out`, as closed
  // outlines.
  void Begin(PathSink& out, const StrokeStyle& style, Progress* progress = nullptr) noexcept;
  // Ends the current subpath of the outline, if there is one, and caps its
  // ends. Call it once the outline is complete.
  void Finish() noexcept;
  // Whether a dash pattern needed more than kMostDashesPerOutline dashes.
  bool DashesCut() const noexcept { return dashesCut_; }
  // Whether a point of the stroke was further away than a position can be, and
  // was clamped to the limit.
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
  // How a line's piece ends where it meets the next line, or how it begins:
  // from its left side to its right, through `middle` if it has one.
  struct Edge {
    Point left;
    Point right;
    Point middle;
    bool hasMiddle = false;
  };
  // A line of the current piece that the stroker has not yet emitted.
  struct Line {
    Point to;
    Way way;
    std::int64_t length = 0;
    Edge start;
    Edge end;
  };
  // The first line of the subpath's first dash, once that dash has ended: its
  // direction, its length, and how its piece ends.
  struct HeldStart {
    Way way;
    std::int64_t length = 0;
    Edge end;
  };

  void StartPart(Point at) noexcept;
  void Segment(Point to) noexcept;
  void EndClosedPart() noexcept;
  void DashStep(Progress& part) noexcept;
  // A dash, or the whole of a subpath if there are no dashes.
  void PieceBegin(Point at) noexcept;
  void PieceLine(Point from, Point to, const Way& way, std::int64_t length) noexcept;
  void PieceEnd(bool closing) noexcept;
  // Ends a dash where the pattern ends it. The beginning of the dash that the
  // subpath began with is held, not emitted.
  void DashEnd() noexcept;
  // Emits the held beginning of the subpath's first dash, if there is one: with
  // an end, or joined by a corner to the dash that ends where the subpath does.
  void EmitHeldStart() noexcept;
  void JoinHeldStart() noexcept;
  // The corner at `at` between `before` and the line that continues from it:
  // emits the corner's piece, and sets how the two lines' pieces end and begin.
  void Join(Point at, const Line& before, const Way& after, std::int64_t afterLength, Edge& end, Edge& start) noexcept;
  void Cap(Point at, const Way& way) noexcept;
  // Half a circle at `at`, on the side that `way` points to: a round cap, or
  // a round join where the outline goes straight back.
  void RoundEnd(Point at, const Way& way) noexcept;
  void Dot(Point at, const Way& way) noexcept;
  Edge Square(Point at, const Way& way) noexcept;
  void Emit(const Edge& start, const Edge& end) noexcept;
  // `at` moved by (x, y), in half-widths of the stroke, in 2^30ths.
  Point Off(Point at, std::int64_t x, std::int64_t y) noexcept;
  // The points between `from`, a half-width from `at` in that direction, and
  // where `from` ends up after rotating by `turn` from x towards -y, in `steps`
  // equal steps, without the two ends.
  void Arc(Point at, const Way& from, Angle turn, std::uint32_t steps) noexcept;

  Progress* progress_ = nullptr;
  PathSink* out_ = nullptr;
  StrokeStyle style_;
  Fixed half_ = 0;
  bool clamped_ = false;

  // Dashes: whether there are any, how many lengths the pattern has in all
  // (twice the number given, if that is odd) and its total length, which length
  // is current, how much of it is left, and whether it is a dash or a gap.
  bool dashed_ = false;
  std::uint8_t dashTotal_ = 0;
  std::int64_t dashCycle_ = 0;
  std::uint8_t dashIndex_ = 0;
  std::int64_t dashLeft_ = 0;
  bool dashOn_ = true;
  std::uint32_t dashesBegun_ = 0;
  bool dashesCut_ = false;
  Way segmentWay_;  // The direction of the line that the dashes lie along.

  // The current subpath of the outline.
  bool inPart_ = false;
  bool partHasSegment_ = false;  // A line, even one of no length, or a close.
  Point partStart_;
  Point current_;

  // The current piece: where it began, its first line, and its last.
  bool inPiece_ = false;
  bool pieceFromStart_ = false;  // It began where the subpath did.
  bool pieceHasLine_ = false;
  bool hasLast_ = false;
  bool startHeld_ = false;  // The subpath's first dash has ended, and `heldStart_` is its beginning.
  Point pieceStart_;
  Line first_;
  Line last_;
  HeldStart heldStart_;
};

}  // namespace bn::draw
