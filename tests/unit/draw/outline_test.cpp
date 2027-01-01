#include "draw/outline.h"

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include "draw/fixed.h"
#include "outline_image.h"

namespace {

using bn::draw::Fixed;
using bn::draw::kFixedOne;
using bn::draw::OutlineBox;
using bn::draw::OutlineReader;
using bn::draw::Point;
using bn::test::OutlineContour;
using bn::test::OutlineOf;

// Records each call as text, with the points in units.
class Told final : public bn::draw::PathSink {
 public:
  void MoveTo(Point to) noexcept override { Say("move", {to}); }
  void LineTo(Point to) noexcept override { Say("line", {to}); }
  void QuadTo(Point control, Point to) noexcept override { Say("quad", {control, to}); }
  void CubicTo(Point control1, Point control2, Point to) noexcept override { Say("cubic", {control1, control2, to}); }
  void ArcTo(Fixed /*radiusX*/, Fixed /*radiusY*/, bn::draw::Angle /*turn*/, bool /*largeArc*/, bool /*sweep*/,
             Point /*to*/) noexcept override {
    things.emplace_back("arc");
  }
  void Close() noexcept override { things.emplace_back("close"); }

  std::vector<std::string> things;

 private:
  // Writes a coordinate in units, and half a unit as ".5".
  static std::string Units(Fixed value) {
    std::string said = std::to_string(value / kFixedOne);
    if (value % kFixedOne != 0) {
      said = (value < 0 && value / kFixedOne == 0 ? "-" : "") + said + (value % (kFixedOne / 2) == 0 ? ".5" : ".?");
    }
    return said;
  }
  void Say(const char* what, std::initializer_list<Point> points) {
    std::string said = what;
    for (const Point& point : points) {
      said += " " + Units(point.x) + "," + Units(point.y);
    }
    things.push_back(said);
  }
};

std::vector<std::string> TellOf(const std::vector<OutlineContour>& contours) {
  const std::vector<std::uint8_t> bytes = OutlineOf(contours);
  Told told;
  EXPECT_TRUE(OutlineReader::Tell(bytes, told));
  return told.things;
}

bool Refused(const std::vector<std::uint8_t>& bytes) {
  Told told;
  return !OutlineReader::Tell(bytes, told);
}

using Things = std::vector<std::string>;

TEST(OutlineReader, PassesAContoursLinesAndCloseToTheSink) {
  EXPECT_EQ(TellOf({{{20, 0, 0}, {20, 700, 0}, {500, 700, 0}, {500, 0, 0}}}),
            (Things{"move 20,0", "line 20,700", "line 500,700", "line 500,0", "close"}));
  EXPECT_EQ(TellOf({{{7, -3, 0}}}), (Things{"move 7,-3", "close"}));
}

TEST(OutlineReader, MakesACurveForEachQuadraticControlPoint) {
  EXPECT_EQ(TellOf({{{0, 0, 0}, {100, 0, 1}, {100, 100, 0}}}), (Things{"move 0,0", "quad 100,0 100,100", "close"}));
  // Two consecutive control points imply a point on the curve between them.
  EXPECT_EQ(TellOf({{{0, 0, 0}, {100, 0, 1}, {100, 101, 1}, {0, 100, 0}}}),
            (Things{"move 0,0", "quad 100,0 100,50.5", "quad 100,101 0,100", "close"}));
  // The curve of a last control point ends at the contour's start.
  EXPECT_EQ(TellOf({{{0, 0, 0}, {100, 0, 0}, {100, 100, 1}}}),
            (Things{"move 0,0", "line 100,0", "quad 100,100 0,0", "close"}));
}

TEST(OutlineReader, BeginsAContourWhoseFirstPointIsOffTheCurve) {
  // The contour begins at its last point, if that is on the curve, and does not
  // return to it at the end.
  EXPECT_EQ(TellOf({{{100, 0, 1}, {100, 100, 0}, {0, 0, 0}}}), (Things{"move 0,0", "quad 100,0 100,100", "close"}));
  // If neither is on the curve, the contour begins halfway between them.
  EXPECT_EQ(
      TellOf({{{100, 0, 1}, {100, 100, 1}, {0, 100, 1}, {0, 0, 1}}}),
      (Things{"move 50,0", "quad 100,0 100,50", "quad 100,100 50,100", "quad 0,100 0,50", "quad 0,0 50,0", "close"}));
  // A single control point makes a curve from that point to itself.
  EXPECT_EQ(TellOf({{{10, 10, 1}}}), (Things{"move 10,10", "quad 10,10 10,10", "close"}));
}

TEST(OutlineReader, PassesCubicCurvesToTheSink) {
  EXPECT_EQ(TellOf({{{0, 0, 0}, {0, 50, 2}, {50, 100, 2}, {100, 100, 0}, {100, 0, 0}}}),
            (Things{"move 0,0", "cubic 0,50 50,100 100,100", "line 100,0", "close"}));
  // If the two control points end the contour, the curve ends at its start.
  EXPECT_EQ(TellOf({{{0, 0, 0}, {100, 0, 0}, {100, 50, 2}, {50, 100, 2}}}),
            (Things{"move 0,0", "line 100,0", "cubic 100,50 50,100 0,0", "close"}));
}

TEST(OutlineReader, DecodesEachPointRelativeToThePreviousOneAcrossContours) {
  EXPECT_EQ(TellOf({{{-300, 250, 0}, {-300, -250, 0}}, {}, {{1000, 2000, 0}, {-1, -1, 0}, {0, 0, 0}}}),
            (Things{"move -300,250", "line -300,-250", "close", "move 1000,2000", "line -1,-1", "line 0,0", "close"}));
}

TEST(OutlineReader, MakesNoCallsForAnOutlineOfNoBytesOrNoContours) {
  Told told;
  EXPECT_TRUE(OutlineReader::Tell({}, told));
  EXPECT_TRUE(OutlineReader::Tell(OutlineOf({}), told));
  EXPECT_TRUE(OutlineReader::Tell(OutlineOf({{}, {}}), told));
  EXPECT_TRUE(told.things.empty());
}

TEST(OutlineReader, ClampsAPointToTheFurthestAllowedPosition) {
  // Both coordinates of the third point are past the limit. The fourth point is
  // relative to the clamped one.
  EXPECT_EQ(TellOf({{{0, 0, 0}, {30000, -30000, 0}, {60000, -60000, 0}, {59999, -59999, 0}}}),
            (Things{"move 0,0", "line 30000,-30000", "line 32767,-32767", "line 32766,-32766", "close"}));
}

TEST(OutlineReader, RejectsBytesThatAreNotAnOutline) {
  const std::vector<std::uint8_t> sound =
      OutlineOf({{{20, 0, 0}, {20, 700, 1}, {500, 700, 0}}, {{100, 100, 0}, {300, 100, 2}, {300, 300, 2}}});
  ASSERT_FALSE(Refused(sound));
  // Every truncated outline.
  for (std::size_t length = 1; length < sound.size(); ++length) {
    EXPECT_TRUE(Refused(std::vector<std::uint8_t>(sound.begin(), sound.begin() + static_cast<std::ptrdiff_t>(length))))
        << length;
  }
  // A point of kind 3, alone and in place of a cubic control point.
  EXPECT_TRUE(Refused({1, 1, 3, 0}));
  EXPECT_FALSE(Refused(OutlineOf({{{0, 0, 0}, {10, 0, 2}, {10, 10, 2}, {0, 10, 0}}})));
  const std::vector<std::uint8_t> noKind = OutlineOf({{{0, 0, 0}, {10, 0, 3}, {10, 10, 2}, {0, 10, 0}}});
  EXPECT_TRUE(Refused(noKind));
  OutlineBox noBox;
  std::uint32_t noPoints = 0;
  EXPECT_FALSE(OutlineReader::Measure(noKind, noBox, noPoints));
  // A number of four bytes.
  EXPECT_TRUE(Refused({1, 1, 0x80, 0x80, 0x80, 0x01, 0}));
  EXPECT_FALSE(Refused({1, 1, 0x80, 0x80, 0x01, 0}));
  // Counts of contours and of points that are too high for the bytes.
  EXPECT_TRUE(Refused({3, 1, 0, 0}));
  EXPECT_TRUE(Refused({1, 3, 0, 0, 0, 0}));
  // One cubic control point, before another point and at the end. Three cubic
  // control points. Two, and then a quadratic one. Two at the start.
  EXPECT_TRUE(Refused(OutlineOf({{{0, 0, 0}, {10, 0, 2}, {10, 10, 0}}})));
  EXPECT_TRUE(Refused(OutlineOf({{{0, 0, 0}, {10, 0, 2}}})));
  EXPECT_TRUE(Refused(OutlineOf({{{0, 0, 0}, {10, 0, 2}, {10, 10, 2}, {0, 10, 2}, {5, 5, 0}}})));
  EXPECT_TRUE(Refused(OutlineOf({{{0, 0, 0}, {10, 0, 2}, {10, 10, 2}, {0, 10, 1}, {5, 5, 0}}})));
  EXPECT_TRUE(Refused(OutlineOf({{{10, 0, 2}, {10, 10, 2}, {0, 0, 0}}})));
  // A cubic control point after a quadratic one.
  EXPECT_TRUE(Refused(OutlineOf({{{0, 0, 0}, {10, 0, 1}, {10, 10, 2}, {0, 10, 2}, {5, 5, 0}}})));
}

TEST(OutlineReader, RejectsMorePointsThanAnOutlineMayHave) {
  OutlineContour many;
  many.reserve(OutlineReader::kMostPoints + 1);
  for (std::uint32_t i = 0; i < OutlineReader::kMostPoints; ++i) {
    many.push_back({static_cast<int>(i % 7), static_cast<int>(i % 5), 0});
  }
  EXPECT_FALSE(Refused(OutlineOf({many})));
  OutlineBox box;
  std::uint32_t points = 0;
  EXPECT_TRUE(OutlineReader::Measure(OutlineOf({many}), box, points));
  EXPECT_EQ(points, OutlineReader::kMostPoints);
  // One point too many, in a second contour and then in the same one.
  EXPECT_TRUE(Refused(OutlineOf({many, {{0, 0, 0}}})));
  EXPECT_FALSE(OutlineReader::Measure(OutlineOf({many, {{0, 0, 0}}}), box, points));
  many.push_back({1, 1, 0});
  EXPECT_TRUE(Refused(OutlineOf({many})));
  EXPECT_FALSE(OutlineReader::Measure(OutlineOf({many}), box, points));
}

TEST(OutlineReader, MeasuresTheBoxAroundEveryPoint) {
  OutlineBox box;
  std::uint32_t points = 99;
  // Control points set three of the four edges.
  ASSERT_TRUE(OutlineReader::Measure(
      OutlineOf({{{20, 0, 0}, {-40, 700, 1}, {500, 650, 0}}, {{100, -30, 0}, {900, 100, 2}, {300, 300, 2}}}), box,
      points));
  EXPECT_TRUE(box.any);
  EXPECT_EQ(box.left, -40);
  EXPECT_EQ(box.right, 900);
  EXPECT_EQ(box.bottom, -30);
  EXPECT_EQ(box.top, 700);
  EXPECT_EQ(points, 6U);
  ASSERT_TRUE(OutlineReader::Measure({}, box, points));
  EXPECT_FALSE(box.any);
  EXPECT_EQ(points, 0U);
  ASSERT_TRUE(OutlineReader::Measure(OutlineOf({{}}), box, points));
  EXPECT_FALSE(box.any);
  // A truncated outline.
  const std::vector<std::uint8_t> sound = OutlineOf({{{20, 0, 0}, {20, 700, 0}}});
  EXPECT_FALSE(OutlineReader::Measure(std::span(sound).first(sound.size() - 1), box, points));
}

TEST(OutlineReader, MakesNoMoreCallsThanThePointsPlusTwiceTheContours) {
  // A linear congruential generator, which gives the same numbers on every run.
  std::uint32_t state = 12345;
  const auto next = [&state] {
    state = (state * 1664525U) + 1013904223U;
    return state >> 8U;
  };
  int told = 0;
  for (int trial = 0; trial < 3000; ++trial) {
    std::vector<OutlineContour> contours(1 + (next() % 4));
    std::size_t points = 0;
    for (OutlineContour& contour : contours) {
      const std::uint32_t count = next() % 12;
      contour.reserve(count);
      for (std::uint32_t i = 0; i < count; ++i) {
        const int x = static_cast<int>(next() % 2000) - 1000;
        const int y = static_cast<int>(next() % 2000) - 1000;
        // Points on the curve and quadratic control points are valid in any
        // order. A few cubic control points make some of the outlines invalid.
        const unsigned kind = next() % 16 == 0 ? 2U : next() % 3 == 0 ? 1U : 0U;
        contour.push_back({x, y, kind});
      }
      points += contour.size();
    }
    const std::vector<std::uint8_t> bytes = OutlineOf(contours);
    Told sink;
    const bool sound = OutlineReader::Tell(bytes, sink);
    EXPECT_LE(sink.things.size(), points + (2 * contours.size()));
    OutlineBox box;
    std::uint32_t counted = 0;
    EXPECT_TRUE(OutlineReader::Measure(bytes, box, counted));
    EXPECT_EQ(counted, points);
    told += sound ? 1 : 0;
  }
  EXPECT_GT(told, 1000);
  EXPECT_LT(told, 3000);
}

}  // namespace
