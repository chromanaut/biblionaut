// The fuzz target for the reader of a glyph's outline (draw/outline.h) and
// for the painter that fills a letter from one (draw/letter.h).
//
// What it is given:
//
//   byte 0        how many rows the painter has memory to fill at once, one
//                 more than its low four bits say
//   bytes 1 to 2  the size, in sixteenths of a pixel to the em
//   bytes 3 to 4  how many units the em has
//   the rest      an outline, or what passes for one
//
// What has to hold, whatever the bytes are:
//
//   - telling the outline twice tells the same things; it tells no more
//     things than the outline has points and twice its contours, each
//     contour begun once and closed once, and never an arc; and an
//     outline whose points cannot be counted is not told to its end;
//   - every point told is inside the box that measuring the outline gives,
//     which is no further out than OutlineReader::kMostUnit, and measuring
//     counts no more points than an outline may have;
//   - measuring a letter says the bytes are not an outline exactly when its
//     points cannot be counted, and otherwise that it is of a size that
//     cannot be, too large, or what it comes to: a picture of 255 pixels
//     either way at the most;
//   - a letter that is begun is drawn in no more steps than it has rows,
//     and ends drawn, or damaged exactly when the outline cannot be told;
//     its picture is drawn inside the bytes given for it, the rest left as
//     they were, and it comes out the same with memory for as few rows at
//     once as the input says as with memory for sixteen;
//   - and it is begun or refused the same way with too little memory for
//     the picture or for a row as it would be with enough, but for saying
//     that there is too little.
//
// The outline, the picture and the painter's memory are each in memory of
// exactly their size, so the sanitizer sees a byte read or written outside
// any of them.

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "draw/fixed.h"
#include "draw/font.h"
#include "draw/letter.h"
#include "draw/outline.h"
#include "fuzz_support.h"

namespace {

using bn::draw::Fixed;
using bn::draw::kFixedOne;
using bn::draw::LetterMeasures;
using bn::draw::LetterPainter;
using bn::draw::LetterStatus;
using bn::draw::OutlineBox;
using bn::draw::OutlineGlyph;
using bn::draw::OutlineReader;
using bn::draw::Point;
using Bytes = std::vector<std::uint8_t>;

// What an outline tells, kept to be looked at.
class Told final : public bn::draw::PathSink {
 public:
  void MoveTo(Point to) noexcept override {
    BN_FUZZ_CHECK(!open_, "a contour was begun inside another");
    open_ = true;
    ++contours;
    Keep(1, {to});
  }
  void LineTo(Point to) noexcept override { Keep(2, {to}); }
  void QuadTo(Point control, Point to) noexcept override { Keep(3, {control, to}); }
  void CubicTo(Point control1, Point control2, Point to) noexcept override { Keep(4, {control1, control2, to}); }
  void ArcTo(Fixed /*radiusX*/, Fixed /*radiusY*/, bn::draw::Angle /*turn*/, bool /*largeArc*/, bool /*sweep*/,
             Point /*to*/) noexcept override {
    BN_FUZZ_CHECK(false, "an outline told an arc");
  }
  void Close() noexcept override {
    BN_FUZZ_CHECK(open_, "a contour was closed that was not begun");
    open_ = false;
    ++things;
    said.push_back(0);
  }

  bool Open() const { return open_; }

  std::size_t things = 0;
  std::size_t contours = 0;
  std::vector<std::int32_t> said;  // What each thing was, and its points.
  std::vector<Point> points;

 private:
  void Keep(std::int32_t what, std::initializer_list<Point> told) {
    BN_FUZZ_CHECK(open_, "a line or a curve outside any contour");
    ++things;
    said.push_back(what);
    for (const Point& point : told) {
      said.push_back(point.x);
      said.push_back(point.y);
      points.push_back(point);
    }
  }
  bool open_ = false;
};

// A letter drawn with memory for so many rows at once: how it ended, what
// it came to, and its picture with the bytes after it.
struct Drawn {
  LetterStatus begun = LetterStatus::kNotBegun;
  LetterStatus ended = LetterStatus::kNotBegun;
  LetterMeasures measures;
  Bytes picture;
};

constexpr std::uint8_t kUntouched = 0xA5;
constexpr std::size_t kSpare = 8;

Drawn Draw(const OutlineGlyph& glyph, std::uint16_t units, Fixed size, std::size_t rows, const LetterMeasures& wanted) {
  Drawn drawn;
  const std::size_t width = std::max<std::size_t>(wanted.width, 1);
  std::vector<std::int16_t> cells(LetterPainter::CellsFor(width, rows));
  Bytes gray(LetterPainter::GrayFor(width, rows));
  const std::size_t bytes = bn::draw::PictureBytes(wanted.width, wanted.height);
  drawn.picture.assign(bytes + kSpare, kUntouched);
  LetterPainter painter(cells, gray);
  drawn.begun = painter.Begin(glyph, units, size, std::span(drawn.picture).first(bytes));
  std::size_t steps = 0;
  if (drawn.begun == LetterStatus::kOk) {
    while (painter.Step()) {
      ++steps;
      BN_FUZZ_CHECK(steps < wanted.height, "a letter took more steps than it has rows");
    }
  } else {
    BN_FUZZ_CHECK(!painter.Step(), "a letter that was not begun was drawn");
  }
  drawn.ended = painter.Status();
  drawn.measures = painter.Measures();
  BN_FUZZ_CHECK(!painter.Step() && painter.Status() == drawn.ended, "a letter that was done went on");
  for (std::size_t i = bytes; i < drawn.picture.size(); ++i) {
    BN_FUZZ_CHECK(drawn.picture[i] == kUntouched, "a byte past the picture was written");
  }
  return drawn;
}

bool Same(const LetterMeasures& a, const LetterMeasures& b) {
  return a.advance == b.advance && a.width == b.width && a.height == b.height && a.left == b.left && a.top == b.top;
}

}  // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  bn::fuzz::Input input(data, size);
  const std::size_t rows = 1 + (input.Byte() & 15U);
  const auto letterSize = static_cast<Fixed>(input.Number16() * (kFixedOne / 16));
  const auto units = static_cast<std::uint16_t>(input.Number16());
  const std::span<const std::uint8_t> rest = input.Rest();
  const Bytes outline(rest.begin(), rest.end());

  // The outline, told and measured.
  OutlineBox box;
  std::uint32_t points = 0;
  const bool counted = OutlineReader::Measure(outline, box, points);
  Told told;
  const bool sound = OutlineReader::Tell(outline, told);
  Told again;
  BN_FUZZ_CHECK(OutlineReader::Tell(outline, again) == sound && again.said == told.said,
                "the same outline told another way the second time");
  BN_FUZZ_CHECK(counted || !sound, "an outline whose points cannot be counted was told to its end");
  if (counted) {
    BN_FUZZ_CHECK(points <= OutlineReader::kMostPoints, "more points than an outline may have");
    BN_FUZZ_CHECK(told.things <= points + (2 * told.contours), "more things told than there are points");
    BN_FUZZ_CHECK(box.any == (points != 0), "a box with no points, or points with no box");
    BN_FUZZ_CHECK(!box.any || (box.left <= box.right && box.bottom <= box.top &&
                               box.left >= -OutlineReader::kMostUnit && box.right <= OutlineReader::kMostUnit &&
                               box.bottom >= -OutlineReader::kMostUnit && box.top <= OutlineReader::kMostUnit),
                  "a box that is inside out, or further out than a point may be");
    for (const Point& point : told.points) {
      BN_FUZZ_CHECK(point.x >= box.left * kFixedOne && point.x <= box.right * kFixedOne &&
                        point.y >= box.bottom * kFixedOne && point.y <= box.top * kFixedOne,
                    "a point was told outside the outline's box");
    }
  }
  BN_FUZZ_CHECK(!sound || !told.Open(), "an outline that was told whole left a contour open");

  // A letter of it.
  const OutlineGlyph glyph{.index = 0, .advance = static_cast<std::uint16_t>(units / 2U), .outline = outline};
  LetterMeasures measures;
  const LetterStatus measured = LetterPainter::Measure(glyph, units, letterSize, measures);
  const bool sized = units != 0 && letterSize > 0 && letterSize <= LetterPainter::kMostSize;
  if (!sized) {
    BN_FUZZ_CHECK(measured == LetterStatus::kBadSize, "a size that cannot be was taken");
  } else if (!counted) {
    BN_FUZZ_CHECK(measured == LetterStatus::kDamaged, "bytes that are no outline were measured as one");
  } else {
    BN_FUZZ_CHECK(measured == LetterStatus::kOk || measured == LetterStatus::kTooLarge,
                  "an outline that can be measured was refused for no reason there is");
  }
  if (measured != LetterStatus::kOk) {
    BN_FUZZ_CHECK(Same(measures, LetterMeasures{}), "a letter that was refused has measures");
    const Drawn refused = Draw(glyph, units, letterSize, rows, LetterMeasures{});
    BN_FUZZ_CHECK(refused.begun == measured && refused.ended == measured, "a letter refused in measuring was begun");
    return 0;
  }
  BN_FUZZ_CHECK((measures.width == 0) == (measures.height == 0), "a picture with a width and no height, or the other");

  const Drawn whole = Draw(glyph, units, letterSize, LetterPainter::kMostStripRows, measures);
  BN_FUZZ_CHECK(whole.begun == LetterStatus::kOk && Same(whole.measures, measures),
                "a letter that was measured was not begun, or is not what was measured");
  const bool nothing = measures.width == 0;
  BN_FUZZ_CHECK(whole.ended == (sound || nothing ? LetterStatus::kOk : LetterStatus::kDamaged),
                "a letter did not end as its outline is told");
  const Drawn strips = Draw(glyph, units, letterSize, rows, measures);
  BN_FUZZ_CHECK(strips.begun == whole.begun && strips.ended == whole.ended, "a letter ended otherwise in strips");
  BN_FUZZ_CHECK(whole.ended != LetterStatus::kOk || strips.picture == whole.picture,
                "a letter came out otherwise in strips of other rows");

  // With a byte too little for the picture, or no row's worth of memory.
  if (!nothing) {
    Bytes small(bn::draw::PictureBytes(measures.width, measures.height) - 1, kUntouched);
    std::vector<std::int16_t> cells(LetterPainter::CellsFor(measures.width, 1));
    Bytes gray(LetterPainter::GrayFor(measures.width, 1));
    LetterPainter cramped(cells, gray);
    BN_FUZZ_CHECK(cramped.Begin(glyph, units, letterSize, small) == LetterStatus::kNoMemory && !cramped.Step(),
                  "a letter was begun in a picture too small for it");
    BN_FUZZ_CHECK(std::all_of(small.begin(), small.end(), [](std::uint8_t byte) { return byte == kUntouched; }),
                  "a picture too small was written in");
    Bytes picture(bn::draw::PictureBytes(measures.width, measures.height));
    LetterPainter noCells(std::span<std::int16_t>(cells).first(cells.size() - 1), gray);
    BN_FUZZ_CHECK(noCells.Begin(glyph, units, letterSize, picture) == LetterStatus::kNoMemory,
                  "a letter was begun with too few cells for a row");
    LetterPainter noGray(cells, std::span<std::uint8_t>(gray).first(gray.size() - 1));
    BN_FUZZ_CHECK(noGray.Begin(glyph, units, letterSize, picture) == LetterStatus::kNoMemory,
                  "a letter was begun with too little gray for a row");
  }
  return 0;
}
