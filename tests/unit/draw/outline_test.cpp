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

// Writes down what it is told, a thing to a line, in units.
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
  // A unit is kFixedOne, and half of one is written as such.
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

TEST(OutlineReader, TellsAContourItsLinesAndThatItCloses) {
  EXPECT_EQ(TellOf({{{20, 0, 0}, {20, 700, 0}, {500, 700, 0}, {500, 0, 0}}}),
            (Things{"move 20,0", "line 20,700", "line 500,700", "line 500,0", "close"}));
  // A contour of one point is where it begins, and closes.
  EXPECT_EQ(TellOf({{{7, -3, 0}}}), (Things{"move 7,-3", "close"}));
}

TEST(OutlineReader, MakesACurveOfEachPointThatPullsOne) {
  // To the point on the outline after it.
  EXPECT_EQ(TellOf({{{0, 0, 0}, {100, 0, 1}, {100, 100, 0}}}), (Things{"move 0,0", "quad 100,0 100,100", "close"}));
  // Two that follow one another have a point half way between them that is
  // not written.
  EXPECT_EQ(TellOf({{{0, 0, 0}, {100, 0, 1}, {100, 101, 1}, {0, 100, 0}}}),
            (Things{"move 0,0", "quad 100,0 100,50.5", "quad 100,101 0,100", "close"}));
  // One at the contour's end curves back to where the contour began.
  EXPECT_EQ(TellOf({{{0, 0, 0}, {100, 0, 0}, {100, 100, 1}}}),
            (Things{"move 0,0", "line 100,0", "quad 100,100 0,0", "close"}));
}

TEST(OutlineReader, BeginsAContourWhoseFirstPointIsNotOnTheOutline) {
  // At its last point, if that is on the outline: which is then not gone
  // to again.
  EXPECT_EQ(TellOf({{{100, 0, 1}, {100, 100, 0}, {0, 0, 0}}}), (Things{"move 0,0", "quad 100,0 100,100", "close"}));
  // And half way between the two, if neither is.
  EXPECT_EQ(
      TellOf({{{100, 0, 1}, {100, 100, 1}, {0, 100, 1}, {0, 0, 1}}}),
      (Things{"move 50,0", "quad 100,0 100,50", "quad 100,100 50,100", "quad 0,100 0,50", "quad 0,0 50,0", "close"}));
  // A contour of one such point is a curve from it to itself.
  EXPECT_EQ(TellOf({{{10, 10, 1}}}), (Things{"move 10,10", "quad 10,10 10,10", "close"}));
}

TEST(OutlineReader, TellsCurvesOfTheThirdDegree) {
  EXPECT_EQ(TellOf({{{0, 0, 0}, {0, 50, 2}, {50, 100, 2}, {100, 100, 0}, {100, 0, 0}}}),
            (Things{"move 0,0", "cubic 0,50 50,100 100,100", "line 100,0", "close"}));
  // One whose two points end the contour comes back to where it began.
  EXPECT_EQ(TellOf({{{0, 0, 0}, {100, 0, 0}, {100, 50, 2}, {50, 100, 2}}}),
            (Things{"move 0,0", "line 100,0", "cubic 100,50 50,100 0,0", "close"}));
}

TEST(OutlineReader, CountsEachPointFromTheOneBeforeAcrossContours) {
  EXPECT_EQ(TellOf({{{-300, 250, 0}, {-300, -250, 0}}, {}, {{1000, 2000, 0}, {-1, -1, 0}, {0, 0, 0}}}),
            (Things{"move -300,250", "line -300,-250", "close", "move 1000,2000", "line -1,-1", "line 0,0", "close"}));
}

TEST(OutlineReader, HasNothingToTellOfAnOutlineOfNoBytesOrNoContours) {
  Told told;
  EXPECT_TRUE(OutlineReader::Tell({}, told));
  EXPECT_TRUE(OutlineReader::Tell(OutlineOf({}), told));
  EXPECT_TRUE(OutlineReader::Tell(OutlineOf({{}, {}}), told));
  EXPECT_TRUE(told.things.empty());
}

TEST(OutlineReader, HoldsAPointAtTheFurthestOneMayBe) {
  // Each step is as far as three bytes say: twice of them is past the
  // furthest, and the point is held there, each way.
  EXPECT_EQ(TellOf({{{0, 0, 0}, {30000, -30000, 0}, {60000, -60000, 0}, {59999, -59999, 0}}}),
            (Things{"move 0,0", "line 30000,-30000", "line 32767,-32767", "line 32766,-32766", "close"}));
}

TEST(OutlineReader, RefusesBytesThatAreNotAnOutline) {
  const std::vector<std::uint8_t> sound =
      OutlineOf({{{20, 0, 0}, {20, 700, 1}, {500, 700, 0}}, {{100, 100, 0}, {300, 100, 2}, {300, 300, 2}}});
  ASSERT_FALSE(Refused(sound));
  // Cut short anywhere.
  for (std::size_t length = 1; length < sound.size(); ++length) {
    EXPECT_TRUE(Refused(std::vector<std::uint8_t>(sound.begin(), sound.begin() + static_cast<std::ptrdiff_t>(length))))
        << length;
  }
  // A point that is none of the three kinds: by itself, and where one of
  // the third degree would make a curve.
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
  // More contours, or more points, than there are bytes for.
  EXPECT_TRUE(Refused({3, 1, 0, 0}));
  EXPECT_TRUE(Refused({1, 3, 0, 0, 0, 0}));
  // A curve of the third degree with one point, with three, with a point
  // off the outline after its two, and as the first thing of a contour.
  EXPECT_TRUE(Refused(OutlineOf({{{0, 0, 0}, {10, 0, 2}, {10, 10, 0}}})));
  EXPECT_TRUE(Refused(OutlineOf({{{0, 0, 0}, {10, 0, 2}}})));
  EXPECT_TRUE(Refused(OutlineOf({{{0, 0, 0}, {10, 0, 2}, {10, 10, 2}, {0, 10, 2}, {5, 5, 0}}})));
  EXPECT_TRUE(Refused(OutlineOf({{{0, 0, 0}, {10, 0, 2}, {10, 10, 2}, {0, 10, 1}, {5, 5, 0}}})));
  EXPECT_TRUE(Refused(OutlineOf({{{10, 0, 2}, {10, 10, 2}, {0, 0, 0}}})));
  // A point of the third degree after one of the second.
  EXPECT_TRUE(Refused(OutlineOf({{{0, 0, 0}, {10, 0, 1}, {10, 10, 2}, {0, 10, 2}, {5, 5, 0}}})));
}

TEST(OutlineReader, RefusesMorePointsThanAnOutlineMayHave) {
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
  // One more, in the same contour or in another.
  EXPECT_TRUE(Refused(OutlineOf({many, {{0, 0, 0}}})));
  EXPECT_FALSE(OutlineReader::Measure(OutlineOf({many, {{0, 0, 0}}}), box, points));
  many.push_back({1, 1, 0});
  EXPECT_TRUE(Refused(OutlineOf({many})));
  EXPECT_FALSE(OutlineReader::Measure(OutlineOf({many}), box, points));
}

TEST(OutlineReader, MeasuresTheBoxRoundEveryPoint) {
  OutlineBox box;
  std::uint32_t points = 99;
  // The points curves are pulled towards among them.
  ASSERT_TRUE(OutlineReader::Measure(
      OutlineOf({{{20, 0, 0}, {-40, 700, 1}, {500, 650, 0}}, {{100, -30, 0}, {900, 100, 2}, {300, 300, 2}}}), box,
      points));
  EXPECT_TRUE(box.any);
  EXPECT_EQ(box.left, -40);
  EXPECT_EQ(box.right, 900);
  EXPECT_EQ(box.bottom, -30);
  EXPECT_EQ(box.top, 700);
  EXPECT_EQ(points, 6U);
  // Nothing, of an outline with no points.
  ASSERT_TRUE(OutlineReader::Measure({}, box, points));
  EXPECT_FALSE(box.any);
  EXPECT_EQ(points, 0U);
  ASSERT_TRUE(OutlineReader::Measure(OutlineOf({{}}), box, points));
  EXPECT_FALSE(box.any);
  // And refuses what ends before it says.
  const std::vector<std::uint8_t> sound = OutlineOf({{{20, 0, 0}, {20, 700, 0}}});
  EXPECT_FALSE(OutlineReader::Measure(std::span(sound).first(sound.size() - 1), box, points));
}

TEST(OutlineReader, TellsNoMoreThingsThanThereArePointsAndTwiceTheContours) {
  // Whatever the bytes: made up from a count that is the same every run.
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
        // Mostly on the outline and of the second degree, which any order
        // of is an outline; now and then of the third, which is not.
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
