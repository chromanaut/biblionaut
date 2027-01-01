#pragma once

#include <array>
#include <cstdint>
#include <string_view>

#include "draw/fixed.h"
#include "draw/svg_number.h"

namespace bn::draw {

// Receives the outline of a shape from SvgPathReader, in the drawing's
// coordinates. Every position is absolute, and each part of the outline starts
// where the previous one ended.
class PathSink {
 public:
  // Begins a new subpath of the outline at `to`.
  virtual void MoveTo(Point to) noexcept = 0;
  virtual void LineTo(Point to) noexcept = 0;
  // Draws a curve with one control point (quadratic) or two (cubic).
  virtual void QuadTo(Point control, Point to) noexcept = 0;
  virtual void CubicTo(Point control1, Point control2, Point to) noexcept = 0;
  // Draws an arc of an ellipse with these two radii and with its axes rotated
  // by `turn`. Four such arcs join two points. `largeArc` selects the two that
  // go more than halfway around, and `sweep` selects an arc that goes from the
  // x axis toward the y axis.
  virtual void ArcTo(Fixed radiusX, Fixed radiusY, Angle turn, bool largeArc, bool sweep, Point to) noexcept = 0;
  // Draws a line back to the start of this subpath, and ends the subpath.
  virtual void Close() noexcept = 0;

 protected:
  ~PathSink() = default;  // Never destroyed through the interface.
};

// The result of reading path data.
enum class SvgPathStatus : std::uint8_t {
  kOk = 0,
  kBadData,  // The data has an error. The path reader has passed on every command before it.
};

// Returns the name of a status, for diagnostics: "ok", "bad data".
const char* SvgPathStatusName(SvgPathStatus status) noexcept;

// Parses SVG path data, the `d` of a `<path>`, and passes its commands to a
// PathSink. docs/svg.md explains the design.
//
// The caller passes the data in pieces of any size, split anywhere, because a
// path can be several megabytes long. The path reader keeps no more than one
// command.
//
// The sink receives simpler commands than the data has: absolute coordinates,
// one command for each set of numbers, a line for `H` and `V`, and every
// control point of a shorthand curve.
//
// Any bytes end in a status. If the data has an error, the path reader passes
// on every command before the one with the error and nothing after it, as SVG
// requires. A number that is too large is not an error: the path reader clamps
// it, and Clamped() returns true.
//
// The path reader examines each byte once, and Step() limits how many commands
// one call passes on. A command makes at most two calls to the sink: one of
// them begins a new subpath after a closed subpath.
class SvgPathReader {
 public:
  explicit SvgPathReader(PathSink& sink) noexcept : sink_(&sink) {}

  // Resets the path reader to parse another path.
  void Reset() noexcept { *this = SvgPathReader(*sink_); }

  // Parses the whole of the next piece, however many commands it has.
  void Feed(std::string_view text) noexcept;

  // Parses the front of `text` until it has passed on `commands` commands, or
  // has parsed all of it. Returns how many bytes it consumed. Pass the rest in
  // the next call. Step() may pass on one command more than requested, because
  // the letter that closes a subpath can also end the number of the previous
  // command. If `commands` is 0, Step() consumes nothing. After an error, it
  // consumes all of `text`.
  [[nodiscard]] std::size_t Step(std::string_view text, std::uint32_t commands) noexcept;

  // Ends the data. This may complete and pass on the last command.
  SvgPathStatus Finish() noexcept;

  SvgPathStatus Status() const noexcept { return status_; }
  // Returns whether the path reader clamped a number, or a position that it
  // computed.
  bool Clamped() const noexcept { return clamped_; }
  // Returns how many commands the path reader has passed on. The count includes
  // a second close in a row, although the sink does not receive it.
  std::uint32_t Commands() const noexcept { return commands_; }
  // Returns the offset of the byte at which the path reader found the error, or
  // the size of the data if it found the error in Finish().
  std::uint32_t ErrorOffset() const noexcept { return errorOffset_; }

 private:
  enum class Curve : std::uint8_t { kNone, kCubic, kQuad };

  void Take(char c) noexcept;
  void EndNumber() noexcept;
  void Store(Number value) noexcept;
  void Emit() noexcept;
  void Fail() noexcept;
  bool WantsFlag() const noexcept;
  // A position with the precision of the parsed numbers, which is far finer
  // than a Point's. The path reader rounds a position only when it passes the
  // position on. So relative coordinates add up correctly, however many and
  // however small they are.
  struct Place {
    Number x = 0;
    Number y = 0;
  };
  // The largest coordinate of a position, which is also the largest that a
  // Point can hold.
  static constexpr Number kFurthest = 2251799812636672;

  // Returns `value` clamped to kFurthest in either direction.
  Number Held(Number value) noexcept;
  // Returns the position in two of the command's numbers, which begin at
  // `index`.
  Place PlaceAt(std::size_t index, bool relative) noexcept;
  Number Along(Number from, std::size_t index, bool relative) noexcept;
  // Returns the previous curve's last control point, mirrored through the
  // current point.
  Place Mirrored() noexcept;
  Point Rounded(Place place) noexcept;
  void BeginDrawing() noexcept;

  PathSink* sink_;
  SvgNumber number_;
  std::array<Number, 7> arguments_{};
  SvgPathStatus status_ = SvgPathStatus::kOk;
  char command_ = 0;                // The command whose numbers the path reader is parsing, or 0 before the first.
  std::uint8_t argumentCount_ = 0;  // How many of its numbers have arrived.
  bool inNumber_ = false;
  bool commaAllowed_ = false;  // Whether a comma may follow, after a number.
  bool commaPending_ = false;  // Whether a number must follow, after a comma.
  bool satisfied_ = true;      // Whether the last command has received a whole set of numbers.
  bool needsMove_ = false;     // Whether the subpath is closed. The next drawing command then begins another at start_.
  bool clamped_ = false;
  Curve lastCurve_ = Curve::kNone;
  Place current_;
  Place start_;
  Place lastControl_;
  std::uint32_t commands_ = 0;
  std::uint32_t bytes_ = 0;
  std::uint32_t errorOffset_ = 0;
};

}  // namespace bn::draw
