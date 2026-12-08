#pragma once

#include <array>
#include <cstdint>
#include <string_view>

#include "draw/fixed.h"
#include "draw/svg_number.h"

namespace bn::draw {

// Receives the outline of a shape as SvgPathReader parses it: the point that
// each part of the outline goes to, in the drawing's own coordinates. Every
// position is absolute, never relative to the previous one, and each part
// starts where the previous one ended.
class PathSink {
 public:
  // Begins a new part of the outline at `to`, without drawing.
  virtual void MoveTo(Point to) noexcept = 0;
  virtual void LineTo(Point to) noexcept = 0;
  // A curve pulled towards one control point, and one pulled towards two.
  virtual void QuadTo(Point control, Point to) noexcept = 0;
  virtual void CubicTo(Point control1, Point control2, Point to) noexcept = 0;
  // Part of an ellipse with these two radii, its axes rotated by `turn`. Of
  // the four such arcs between two points, `largeArc` selects the two that go
  // more than halfway around, and `sweep` selects the one of those that turns
  // from the x axis towards the y axis.
  virtual void ArcTo(Fixed radiusX, Fixed radiusY, Angle turn, bool largeArc, bool sweep, Point to) noexcept = 0;
  // Draws back to where this part of the outline began, and ends it.
  virtual void Close() noexcept = 0;

 protected:
  ~PathSink() = default;  // Never destroyed through the interface.
};

// How reading path data ended.
enum class SvgPathStatus : std::uint8_t {
  kOk = 0,
  kBadData,  // The data is not path data from some point on. The path reader has passed on everything before it.
};

// The name of a status, for diagnostics: "ok", "bad data".
const char* SvgPathStatusName(SvgPathStatus status) noexcept;

// Parses SVG path data, the `d` of a `<path>`, and passes the commands it
// draws to a PathSink.
//
// The caller supplies the data in pieces of any size, split anywhere, so the
// path reader can parse it as it comes out of a file and the whole path never
// has to be in memory: one path in a book is over 3 MB long. The object is 168
// bytes on the device.
//
// The commands the sink receives are simpler than the commands in the data.
// The path reader converts relative coordinates to absolute ones, and splits
// a command written once and followed by several sets of numbers into several
// commands. It converts horizontal and vertical lines to ordinary lines, and
// supplies the first control point of a curve that takes it from the curve
// before.
//
// The path reader does not trust the data. Whatever bytes it holds, reading
// ends with a status. When the data contains an error, the path reader passes
// on everything before the command with the error and nothing after it, as
// SVG requires. A number too large to hold is not an error: the path reader
// clamps it to the largest value that fits, and Clamped() reports it.
//
// Nor can the data make a call take long. The path reader examines each byte
// once, and Step() returns once it has passed the sink as many commands as the
// caller asked for. So a caller that reads a path one piece at a time decides
// how much one piece may draw. A command is one call to the sink, or two where
// it begins a new outline after the previous one was closed.
class SvgPathReader {
 public:
  explicit SvgPathReader(PathSink& sink) noexcept : sink_(&sink) {}

  // Resets the path reader to parse another path.
  void Reset() noexcept { *this = SvgPathReader(*sink_); }

  // Parses the next piece of the data, all of it, however much it draws.
  void Feed(std::string_view text) noexcept;

  // Consumes bytes from the front of `text` until it has passed the sink
  // `commands` commands or has consumed them all, and returns how many bytes
  // it consumed: the rest is for the next call. It can pass one command more
  // than the caller asked for, because the letter that closes an outline can
  // also be what ends the number before it. Asked for no commands, it
  // consumes nothing.
  [[nodiscard]] std::size_t Step(std::string_view text, std::uint32_t commands) noexcept;

  // Signals that the data has ended, which may complete its last command.
  SvgPathStatus Finish() noexcept;

  SvgPathStatus Status() const noexcept { return status_; }
  // A number, or a position computed from one, was clamped to the largest
  // value that fits.
  bool Clamped() const noexcept { return clamped_; }
  // Commands passed to the sink so far.
  std::uint32_t Commands() const noexcept { return commands_; }
  // How many bytes the path reader had read when it found the error.
  std::uint32_t ErrorOffset() const noexcept { return errorOffset_; }

 private:
  enum class Curve : std::uint8_t { kNone, kCubic, kQuad };

  void Take(char c) noexcept;
  void EndNumber() noexcept;
  void Store(Number value) noexcept;
  void Emit() noexcept;
  void Fail() noexcept;
  bool WantsFlag() const noexcept;
  // A position as the path reader keeps it while it parses the path: at the
  // precision of the parsed numbers, which is far finer than a Point. So
  // relative coordinates written with more decimal places than a Point holds
  // still add up to the right position, however many of them there are. The
  // path reader rounds a position to a Point only when it passes the position
  // on.
  struct Place {
    Number x = 0;
    Number y = 0;
  };
  // The furthest a position can be from the origin: the largest value a Point
  // can hold.
  static constexpr Number kFurthest = 2251799812636672;

  // Returns `value`, or the furthest a position can be if `value` lies
  // beyond that.
  Number Held(Number value) noexcept;
  // The position given by two of the command's numbers, starting at `index`.
  Place PlaceAt(std::size_t index, bool relative) noexcept;
  Number Along(Number from, std::size_t index, bool relative) noexcept;
  // The previous curve's control point, reflected through the point where
  // that curve ended.
  Place Mirrored() noexcept;
  Point Rounded(Place place) noexcept;
  void BeginDrawing() noexcept;

  PathSink* sink_;
  SvgNumber number_;
  std::array<Number, 7> arguments_{};
  SvgPathStatus status_ = SvgPathStatus::kOk;
  char command_ = 0;                // The command whose numbers are being read; 0 before the first.
  std::uint8_t argumentCount_ = 0;  // How many of its numbers have been read.
  bool inNumber_ = false;
  bool commaAllowed_ = false;  // A number has just ended, so a comma may follow.
  bool commaPending_ = false;  // A comma arrived, so a number must follow.
  bool satisfied_ = true;      // The last command read has received the numbers it needs.
  bool needsMove_ = false;     // The outline was closed: the next drawing command starts from the same point.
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
