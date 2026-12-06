#include <gtest/gtest.h>

#include <cstdint>
#include <span>
#include <vector>

#include "font/stems.h"

// Outlines made here, at 30 pixels to the em, in 64ths of a pixel: a stem's
// straight edge has to be a sixth of the em long at the least (320), and the
// stem no wider than that. Each moves the pen 32 pixels, past all of it,
// unless a test says otherwise.

namespace {

using bn::font_tool::LineUpStems;
using bn::font_tool::OutlinePoint;
using bn::font_tool::PointKind;
using bn::font_tool::StemsLinedUp;

constexpr std::uint16_t kSize = 30;
constexpr std::int32_t kAdvance = 32 * 64;

OutlinePoint P(std::int32_t x, std::int32_t y, PointKind kind = PointKind::kOn) {
  return OutlinePoint{.x = x, .y = y, .kind = kind};
}

struct Outline {
  std::vector<OutlinePoint> points;
  std::vector<std::uint16_t> ends;

  void Add(const std::vector<OutlinePoint>& contour) {
    points.insert(points.end(), contour.begin(), contour.end());
    ends.push_back(static_cast<std::uint16_t>(points.size() - 1));
  }

  // A rectangle, going round it clockwise as TrueType does (y up), or the
  // other way, as PostScript does.
  void Rectangle(std::int32_t left, std::int32_t bottom, std::int32_t right, std::int32_t top, bool clockwise = true) {
    if (clockwise) {
      Add({P(left, bottom), P(left, top), P(right, top), P(right, bottom)});
    } else {
      Add({P(left, bottom), P(right, bottom), P(right, top), P(left, top)});
    }
  }

  StemsLinedUp LineUp(std::int32_t advance = kAdvance) { return LineUpStems(points, ends, kSize, advance); }

  std::vector<std::int32_t> Xs() const {
    std::vector<std::int32_t> xs;
    xs.reserve(points.size());
    for (const OutlinePoint& point : points) {
      xs.push_back(point.x);
    }
    return xs;
  }
};

TEST(FontStems, MovesAStemSoThatItsLeftEdgeIsOnAPixelsAndKeepsItsWidth) {
  for (const bool clockwise : {true, false}) {
    Outline outline;
    // 1.30 pixels in, 2.45 wide.
    outline.Rectangle(83, 0, 240, 1024, clockwise);
    const StemsLinedUp lined = outline.LineUp();
    EXPECT_EQ(lined.stems, 1U);
    EXPECT_TRUE(lined.moved);
    EXPECT_EQ(outline.Xs(), clockwise ? (std::vector<std::int32_t>{64, 64, 221, 221})
                                      : (std::vector<std::int32_t>{64, 221, 221, 64}));
    // Nothing moves up or down.
    EXPECT_EQ(outline.points[1].y, clockwise ? 1024 : 0);
  }
}

TEST(FontStems, TakesAStemHalfAPixelOutToTheLeft) {
  Outline outline;
  outline.Rectangle(96, 0, 253, 1024);
  EXPECT_TRUE(outline.LineUp().moved);
  EXPECT_EQ(outline.Xs(), (std::vector<std::int32_t>{64, 64, 221, 221}));
}

TEST(FontStems, LeavesAStemOnAPixelsEdgeWhereItIs) {
  Outline outline;
  outline.Rectangle(128, 0, 285, 1024);
  const StemsLinedUp lined = outline.LineUp();
  EXPECT_EQ(lined.stems, 1U);
  EXPECT_FALSE(lined.moved);
  EXPECT_EQ(outline.Xs(), (std::vector<std::int32_t>{128, 128, 285, 285}));
}

TEST(FontStems, MovesTheStemsAfterTheFirstByTheirDistanceFromItAndWhatIsBetweenInProportion) {
  Outline outline;
  // 3.06 pixels in, moved 4 64ths left; and 8.45 pixels after it, put 8
  // after it, 33 left. (The other way, 60 and 31 right, moves a stem further.)
  outline.Rectangle(196, 0, 353, 1024);
  outline.Rectangle(737, 0, 894, 1024);
  // Too short to be a stem, between them: from 147 to 207 of the 384
  // between the first's right edge and the second's left.
  outline.Rectangle(500, 1100, 560, 1200);
  const StemsLinedUp lined = outline.LineUp();
  EXPECT_EQ(lined.stems, 2U);
  EXPECT_EQ(lined.left, -4);
  EXPECT_EQ(lined.right, -33);
  EXPECT_EQ(outline.Xs(), (std::vector<std::int32_t>{192, 192, 349, 349, 704, 704, 861, 861,
                                                     // -4 - 29 * 147 / 384 and -4 - 29 * 207 / 384.
                                                     485, 485, 540, 540}));
}

TEST(FontStems, KeepsTheRoomBetweenTwoStemsWithinHalfAPixelOfTheFonts) {
  Outline outline;
  // 30 64ths past an edge, and 4.06 pixels after it. Each to its own
  // nearest edge, 30 left and 30 right, they would be 5 pixels apart; put
  // 4 apart, the first 30 left and the second 34.
  outline.Rectangle(30, 0, 100, 1024);
  outline.Rectangle(290, 0, 360, 1024);
  const StemsLinedUp lined = outline.LineUp();
  EXPECT_EQ(lined.stems, 2U);
  EXPECT_EQ(lined.left, -30);
  EXPECT_EQ(lined.right, -34);
  EXPECT_EQ(outline.Xs(), (std::vector<std::int32_t>{0, 0, 70, 70, 256, 256, 326, 326}));
}

TEST(FontStems, MovesWhatIsBeyondTheOutermostStemsWithThem) {
  Outline outline;
  outline.Rectangle(196, 0, 353, 1024);
  // A foot to the left, and one to the right.
  outline.Rectangle(100, 0, 180, 60);
  outline.Rectangle(400, 0, 500, 60);
  EXPECT_EQ(outline.LineUp().stems, 1U);
  EXPECT_EQ(outline.Xs(), (std::vector<std::int32_t>{192, 192, 349, 349, 96, 96, 176, 176, 396, 396, 496, 496}));
}

TEST(FontStems, FindsTheOtherSideOfAStemWhereItIsACurve) {
  // A straight right edge, as a d's stem has, and on the left a curve, the
  // side of the bowl, nearest the stem at the middle, 20 64ths in from its
  // ends there: where the stem is narrowest, from 326 to 470, and its left
  // edge goes to the pixel's at 320, everything moving with it.
  Outline outline;
  outline.Add({P(306, 0), P(346, 512, PointKind::kQuadratic), P(306, 1024), P(470, 1024), P(470, 0)});
  const StemsLinedUp lined = outline.LineUp();
  EXPECT_EQ(lined.stems, 1U);
  EXPECT_EQ(outline.Xs(), (std::vector<std::int32_t>{300, 340, 300, 464, 464}));
}

TEST(FontStems, FindsTheStemBesideAnArmJoinedToItsMiddle) {
  // An arm out to the right halfway up, as an E's middle arm is: across the
  // middle the ink runs on past a sixth of the em, and a quarter of the way
  // up or down it is the stem's.
  Outline outline;
  outline.Add({P(100, 0), P(100, 1024), P(250, 1024), P(250, 560), P(900, 560), P(900, 480), P(250, 480), P(250, 0)});
  EXPECT_EQ(outline.LineUp().stems, 1U);
  EXPECT_EQ(outline.Xs(), (std::vector<std::int32_t>{128, 128, 278, 278, 928, 928, 278, 278}));
}

TEST(FontStems, MovesAGlyphThatWouldReachPastItsAdvanceAPixelBack) {
  // A stem moved 28 64ths right to line it up, with a foot reaching to 9.84
  // pixels, which the pen moves 10 for: 10.28 would be in the next letter's
  // room, so everything goes 36 left instead, the stem still lined up.
  Outline outline;
  outline.Rectangle(100, 0, 250, 1024);
  outline.Rectangle(300, 0, 630, 60);
  const StemsLinedUp lined = outline.LineUp(640);
  EXPECT_EQ(lined.stems, 1U);
  EXPECT_TRUE(lined.moved);
  // Both sides moved as the stem did, which the pen's step takes in.
  EXPECT_EQ(lined.left, -36);
  EXPECT_EQ(lined.right, -36);
  EXPECT_EQ(outline.Xs(), (std::vector<std::int32_t>{64, 64, 214, 214, 264, 264, 594, 594}));
}

TEST(FontStems, LeavesAGlyphThatWouldReachPastItsAdvanceEitherWayAsItWas) {
  // As above, with a foot to the left too, from 10 64ths after the pen,
  // which a pixel back would take before it.
  Outline outline;
  outline.Rectangle(100, 0, 250, 1024);
  outline.Rectangle(300, 0, 630, 60);
  outline.Rectangle(10, 0, 80, 60);
  const StemsLinedUp lined = outline.LineUp(640);
  EXPECT_EQ(lined.stems, 0U);
  EXPECT_FALSE(lined.moved);
  EXPECT_EQ(lined.left, 0);
  EXPECT_EQ(lined.right, 0);
  EXPECT_EQ(outline.Xs(), (std::vector<std::int32_t>{100, 100, 250, 250, 300, 300, 630, 630, 10, 10, 80, 80}));
  // With room to the right it is lined up where it is.
  EXPECT_EQ(outline.LineUp(704).stems, 1U);
  EXPECT_EQ(outline.Xs(), (std::vector<std::int32_t>{128, 128, 278, 278, 328, 328, 658, 658, 38, 38, 108, 108}));
}

TEST(FontStems, TakesStemsThatOverlapAcrossAsOne) {
  Outline outline;
  outline.Rectangle(100, 0, 250, 1024);
  outline.Rectangle(110, 1100, 260, 2000);
  EXPECT_EQ(outline.LineUp().stems, 1U);
  EXPECT_EQ(outline.Xs(), (std::vector<std::int32_t>{128, 128, 278, 278, 138, 138, 288, 288}));
}

TEST(FontStems, LeavesAnOutlineWithNoStemAsItIs) {
  const std::vector<std::int32_t> slanting = {100, 200, 600, 500};
  {
    Outline outline;
    outline.Add({P(100, 0), P(200, 1024), P(600, 1024), P(500, 0)});
    EXPECT_EQ(outline.LineUp().stems, 0U);
    EXPECT_EQ(outline.Xs(), slanting);
  }
  {
    // A round letter: a ring of quadratic control points alone.
    Outline outline;
    outline.Add({P(100, 100, PointKind::kQuadratic), P(100, 900, PointKind::kQuadratic),
                 P(900, 900, PointKind::kQuadratic), P(900, 100, PointKind::kQuadratic)});
    EXPECT_EQ(outline.LineUp().stems, 0U);
  }
  {
    // Straight and vertical, but under a sixth of the em long; and as long,
    // but wider than a sixth.
    Outline outline;
    outline.Rectangle(100, 0, 250, 300);
    outline.Rectangle(1000, 0, 1400, 1024);
    const StemsLinedUp lined = outline.LineUp();
    EXPECT_EQ(lined.stems, 0U);
    EXPECT_FALSE(lined.moved);
    EXPECT_EQ(outline.Xs(), (std::vector<std::int32_t>{100, 100, 250, 250, 1000, 1000, 1400, 1400}));
  }
}

TEST(FontStems, LeavesAnOutlineWhoseContoursDoNotFitItsPointsAsItIs) {
  Outline outline;
  outline.Rectangle(83, 0, 240, 1024);
  outline.ends = {5};
  EXPECT_EQ(outline.LineUp().stems, 0U);
  outline.ends = {2, 1};
  EXPECT_EQ(outline.LineUp().stems, 0U);
  EXPECT_EQ(LineUpStems(outline.points, {}, kSize, kAdvance).stems, 0U);
  outline.ends = {3};
  EXPECT_EQ(LineUpStems(outline.points, outline.ends, 0, kAdvance).stems, 0U);
  EXPECT_EQ(outline.Xs(), (std::vector<std::int32_t>{83, 83, 240, 240}));
}

}  // namespace
