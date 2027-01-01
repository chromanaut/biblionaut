// The fuzz target for SVG path data. It tests the path reader
// (draw/svg_path.h), the flattener that divides its curves into lines
// (draw/flatten.h), and the filler that receives those lines (draw/fill.h).
//
// The input:
//
//   byte 0    bits 0 to 2: how many bytes of the data the target passes to the
//             path reader in each call
//             bits 3 and 4: how many commands the target requests in each call
//             bits 5 and 6: the matrix that transforms every point
//             bit 7: the fill rule
//   byte 1    bits 0 and 1: the tolerance, which is how far a line may lie from
//             its curve
//             bits 2 to 4: how many rows a strip has
//             bit 5: the target tells the flattener which strip it draws
//             (PathFlattener::KeepTo())
//   the rest  path data, or bytes that look like it
//
// The target draws the shape twice into a picture of kWidth by kHeight pixels:
// once whole, and once in strips from pieces of the data, as bytes 0 and 1
// specify. It reads the data again for each strip. It checks that:
//
//   - a call consumes at least one byte, and no more than the target passed. It
//     passes on at most one command more than the target requested. If the
//     target requests none, the call consumes nothing;
//   - after an error, the path reader passes on no more commands and consumes
//     the remaining bytes. The offset of the error is not past the end of the
//     data;
//   - a line becomes one line, a curve at most kMostLinesPerCurve, and an arc
//     at most kMostLinesPerArc;
//   - no line comes before the start of an outline;
//   - a line adds to at most MostCellsPerLine() cells. A fill examines each
//     pixel at most once, and resets every cell to zero;
//   - the filler writes nothing outside the strip;
//   - every reading passes on the same commands, and ends with the same status;
//   - the two pictures are the same, byte for byte, whether or not the
//     flattener knows the strip.
//
// kMostLines limits the work for each input.

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "draw/fill.h"
#include "draw/fixed.h"
#include "draw/flatten.h"
#include "draw/svg_path.h"
#include "draw/svg_transform.h"
#include "fuzz_support.h"

namespace {

using bn::draw::Angle;
using bn::draw::Filler;
using bn::draw::FillRule;
using bn::draw::Fixed;
using bn::draw::kFixedOne;
using bn::draw::Matrix;
using bn::draw::PathFlattener;
using bn::draw::Point;
using bn::draw::SvgPathReader;
using bn::draw::SvgPathStatus;

constexpr std::size_t kWidth = 40;
constexpr std::size_t kHeight = 28;

constexpr std::array<std::size_t, 8> kPieces = {SIZE_MAX, 1, 2, 3, 7, 16, 100, 513};
constexpr std::array<std::uint32_t, 4> kCommandsACall = {64, 1, 2, 16};
// The transforms: none, one that keeps a shape inside the picture, one that
// rotates and skews, and one with a factor near the largest possible. The last
// one also flips the picture vertically.
constexpr std::array<std::string_view, 4> kTransforms = {
    "", "translate(4 3) scale(2)", "matrix(0.8 0.3 -0.5 1.1 12 -2)", "translate(20 14) scale(2047 -900)"};
// A sixteenth of a pixel, a quarter, a whole pixel, and a 256th.
constexpr std::array<Fixed, 4> kTolerances = {256, 1024, 4096, 16};
constexpr std::array<std::size_t, 8> kStripRows = {kHeight, 1, 2, 3, 5, 8, 13, 27};

// The target stops a drawing after this many lines. A few bytes of path data
// can demand millions of lines, because one arc can become 32,768 of them.
// Drawing them all would take long and test nothing more.
constexpr std::uint64_t kMostLines = 200000;

// The guard bytes on each side of a strip, which change if the filler writes
// outside the strip.
constexpr std::size_t kGuardBytes = 32;
constexpr std::uint8_t kGuard = 0xA5;

// Passes lines from the flattener to the filler, and checks that each line adds
// to at most `mostCells` cells.
class Lines final : public bn::draw::LineSink {
 public:
  Lines(Filler& filler, std::uint32_t mostCells) noexcept : filler_(filler), mostCells_(mostCells) {}

  void MoveTo(Point to) noexcept override {
    const std::uint32_t before = filler_.CellsTouched();
    filler_.MoveTo(to);
    Cost(before);
    begun_ = true;
  }
  void LineTo(Point to) noexcept override {
    BN_FUZZ_CHECK(begun_, "a line came before any outline had begun");
    const std::uint32_t before = filler_.CellsTouched();
    filler_.LineTo(to);
    Cost(before);
  }
  void Close() noexcept override {
    const std::uint32_t before = filler_.CellsTouched();
    filler_.Close();
    Cost(before);
  }

 private:
  void Cost(std::uint32_t before) const noexcept {
    BN_FUZZ_CHECK(filler_.CellsTouched() - before <= mostCells_, "a line added to more cells than a line may");
  }

  Filler& filler_;
  std::uint32_t mostCells_;
  bool begun_ = false;
};

// Passes commands from the path reader to the flattener. Records each command,
// and checks that it becomes no more lines than it may.
class Commands final : public bn::draw::PathSink {
 public:
  Commands(PathFlattener& flattener, std::string& told) noexcept : flattener_(flattener), told_(told) {}

  void MoveTo(Point to) noexcept override {
    Tell('M', {to});
    const std::uint32_t before = flattener_.Lines();
    flattener_.MoveTo(to);
    BN_FUZZ_CHECK(flattener_.Lines() == before, "the start of an outline was a line");
  }
  void LineTo(Point to) noexcept override {
    Tell('L', {to});
    const std::uint32_t before = flattener_.Lines();
    flattener_.LineTo(to);
    BN_FUZZ_CHECK(flattener_.Lines() - before == 1, "a line was not one line");
  }
  void QuadTo(Point control, Point to) noexcept override {
    Tell('Q', {control, to});
    const std::uint32_t before = flattener_.Lines();
    flattener_.QuadTo(control, to);
    Curve(before);
  }
  void CubicTo(Point control1, Point control2, Point to) noexcept override {
    Tell('C', {control1, control2, to});
    const std::uint32_t before = flattener_.Lines();
    flattener_.CubicTo(control1, control2, to);
    Curve(before);
  }
  void ArcTo(Fixed radiusX, Fixed radiusY, Angle turn, bool largeArc, bool sweep, Point to) noexcept override {
    Tell('A', {{.x = radiusX, .y = radiusY},
               {.x = static_cast<Fixed>(turn >> 1U), .y = (largeArc ? 2 : 0) + (sweep ? 1 : 0)},
               to});
    const std::uint32_t before = flattener_.Lines();
    flattener_.ArcTo(radiusX, radiusY, turn, largeArc, sweep, to);
    BN_FUZZ_CHECK(flattener_.Lines() - before <= PathFlattener::kMostLinesPerArc,
                  "an arc became more lines than an arc may");
  }
  void Close() noexcept override {
    Tell('Z', {});
    const std::uint32_t before = flattener_.Lines();
    flattener_.Close();
    BN_FUZZ_CHECK(flattener_.Lines() == before, "the closing of an outline was counted as a line");
  }

 private:
  void Tell(char kind, std::initializer_list<Point> points) noexcept {
    told_ += kind;
    for (const Point point : points) {
      told_ += std::to_string(point.x) + "," + std::to_string(point.y) + " ";
    }
  }
  void Curve(std::uint32_t before) const noexcept {
    const std::uint32_t lines = flattener_.Lines() - before;
    BN_FUZZ_CHECK(lines >= 1 && lines <= PathFlattener::kMostLinesPerCurve,
                  "a curve became no line, or more than a curve may");
  }

  PathFlattener& flattener_;
  std::string& told_;
};

// The result of drawing the data.
struct Drawing {
  std::vector<std::uint8_t> picture;
  std::string told;  // The commands that the path reader passed on for the first strip.
  SvgPathStatus status = SvgPathStatus::kOk;
  std::uint32_t errorOffset = 0;
  std::uint32_t commands = 0;
  bool clamped = false;
  bool leftOff = false;  // The drawing reached kMostLines before its end.
};

Drawing Draw(std::string_view data, std::size_t piece, std::uint32_t commandsACall, const Matrix& matrix,
             Fixed tolerance, std::size_t stripRows, bool keep, FillRule rule) {
  Drawing drawing;
  drawing.picture.assign(kWidth * kHeight, 255);
  std::uint64_t lines = 0;
  for (std::size_t top = 0; top < kHeight && !drawing.leftOff; top += stripRows) {
    const std::size_t rows = std::min(stripRows, kHeight - top);
    // The strip and its cells have separate allocations of exactly the size
    // that they need. The guard bytes on each side of the strip must not
    // change.
    std::vector<std::uint8_t> strip((kWidth * rows) + (2 * kGuardBytes), kGuard);
    const std::span<std::uint8_t> gray = std::span(strip).subspan(kGuardBytes, kWidth * rows);
    std::ranges::fill(gray, std::uint8_t{255});
    std::vector<std::int16_t> cells(Filler::CellsFor(kWidth, rows));
    Filler filler;
    BN_FUZZ_CHECK(filler.Begin(gray, kWidth, static_cast<std::int32_t>(top), cells),
                  "a strip of the picture was refused");
    Lines watched(filler, Filler::MostCellsPerLine(kWidth, static_cast<std::uint32_t>(rows)));
    PathFlattener flattener(watched, matrix, tolerance);
    if (keep) {
      flattener.KeepTo(
          {.x = 0, .y = static_cast<Fixed>(top * kFixedOne)},
          {.x = static_cast<Fixed>(kWidth * kFixedOne), .y = static_cast<Fixed>((top + rows) * kFixedOne)});
    }
    std::string told;
    Commands commands(flattener, told);
    SvgPathReader reader(commands);

    BN_FUZZ_CHECK(reader.Step(data, 0) == 0 && reader.Commands() == 0, "a reader asked for no commands did something");
    bool failed = false;
    for (std::size_t at = 0; at < data.size() && !drawing.leftOff;) {
      std::string_view bytes = data.substr(at, piece);
      at += bytes.size();
      while (!bytes.empty() && !drawing.leftOff) {
        const std::uint32_t before = reader.Commands();
        const std::size_t took = reader.Step(bytes, commandsACall);
        BN_FUZZ_CHECK(took >= 1 && took <= bytes.size(), "a call took nothing, or more than it was given");
        BN_FUZZ_CHECK(reader.Commands() - before <= commandsACall + 1,
                      "a call gave more commands than it was asked for and one");
        if (failed) {
          BN_FUZZ_CHECK(reader.Commands() == before && took == bytes.size(),
                        "a reader went on after a mistake, or did not take what it was given");
        }
        failed = reader.Status() != SvgPathStatus::kOk;
        bytes.remove_prefix(took);
        drawing.leftOff = lines + flattener.Lines() > kMostLines;
      }
    }
    const SvgPathStatus status = reader.Finish();
    BN_FUZZ_CHECK(!failed || status == SvgPathStatus::kBadData, "a mistake in the data was forgotten by its end");
    BN_FUZZ_CHECK(reader.Finish() == status, "the end of a reading changed when it was asked for again");
    BN_FUZZ_CHECK(reader.ErrorOffset() <= data.size(), "a mistake is said to be past the end of the data");
    lines += flattener.Lines();

    const std::uint32_t visitedBefore = filler.PixelsVisited();
    filler.Fill(rule, 0);
    BN_FUZZ_CHECK(filler.PixelsVisited() - visitedBefore <= kWidth * rows, "filling looked at a pixel twice");
    BN_FUZZ_CHECK(std::all_of(cells.begin(), cells.begin() + static_cast<std::ptrdiff_t>(kWidth * rows),
                              [](std::int16_t cell) { return cell == 0; }),
                  "filling left something in a cell");
    BN_FUZZ_CHECK(
        std::all_of(strip.begin(), strip.begin() + kGuardBytes, [](std::uint8_t byte) { return byte == kGuard; }) &&
            std::all_of(strip.end() - kGuardBytes, strip.end(), [](std::uint8_t byte) { return byte == kGuard; }),
        "something was written outside the strip");
    std::ranges::copy(gray, drawing.picture.begin() + static_cast<std::ptrdiff_t>(top * kWidth));

    if (drawing.leftOff) {
      break;
    }
    if (top == 0) {
      drawing.told = told;
      drawing.status = status;
      drawing.errorOffset = reader.ErrorOffset();
      drawing.commands = reader.Commands();
      drawing.clamped = reader.Clamped();
    } else {
      // The reading for each strip must give the same result as the reading for
      // the first.
      BN_FUZZ_CHECK(told == drawing.told && status == drawing.status && reader.ErrorOffset() == drawing.errorOffset &&
                        reader.Commands() == drawing.commands && reader.Clamped() == drawing.clamped,
                    "the data was read differently for one strip than for another");
    }
  }
  return drawing;
}

}  // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  bn::fuzz::Input input(data, size);
  const unsigned first = input.Byte();
  const unsigned second = input.Byte();
  const std::span<const std::uint8_t> rest = input.Rest();
  // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): bytes, as the characters they are.
  const std::string_view pathData(reinterpret_cast<const char*>(rest.data()), rest.size());

  Matrix matrix;
  bool clamped = false;
  BN_FUZZ_CHECK(bn::draw::ParseSvgTransform(kTransforms[(first >> 5U) & 3U], matrix, clamped),
                "a transform of the target's own was refused");
  const FillRule rule = (first & 0x80U) != 0 ? FillRule::kEvenOdd : FillRule::kNonZero;
  const Fixed tolerance = kTolerances[second & 3U];

  const Drawing whole = Draw(pathData, SIZE_MAX, kCommandsACall[0], matrix, tolerance, kHeight, false, rule);
  const Drawing cut = Draw(pathData, kPieces[first & 7U], kCommandsACall[(first >> 3U) & 3U], matrix, tolerance,
                           kStripRows[(second >> 2U) & 7U], (second & 0x20U) != 0, rule);
  if (whole.leftOff || cut.leftOff) {
    return 0;
  }
  BN_FUZZ_CHECK(cut.told == whole.told, "data cut up gave other commands than the same data whole");
  BN_FUZZ_CHECK(cut.status == whole.status && cut.errorOffset == whole.errorOffset && cut.commands == whole.commands &&
                    cut.clamped == whole.clamped,
                "data cut up ended differently from the same data whole");
  BN_FUZZ_CHECK(cut.picture == whole.picture, "a shape drawn in strips is not the shape drawn whole");
  return 0;
}
