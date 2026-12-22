#include <ft2build.h>  // IWYU pragma: keep (it defines FT_FREETYPE_H)
#include <gtest/gtest.h>
#include FT_FREETYPE_H

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <random>
#include <span>
#include <string>
#include <vector>

#include "font/stems.h"
#include "font_stems_reference.h"

// The tests make outlines here at 30 pixels to the em, in 64ths of a pixel. A
// stem's straight edge must be at least a sixth of the em long (320), and the
// stem no wider than that. Each outline moves the pen 32 pixels, past all of
// its points, unless a test specifies otherwise.
//
// BN_COURIER_PRIME_DIR is the folder that the build downloaded Courier Prime's
// font files into, and BN_TEST_NOTO_DIR the folder of the two Noto files that
// a build with tests downloads.

namespace {

using bn::font_tool::LineUpStems;
using bn::font_tool::OutlinePoint;
using bn::font_tool::PointKind;
using bn::font_tool::StemsLinedUp;
using bn::font_tool::StemWork;
using bn::test::LineUpStemsReference;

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

  // Adds a rectangle, traced clockwise as TrueType traces a contour (y up), or
  // counterclockwise, as PostScript does.
  void Rectangle(std::int32_t left, std::int32_t bottom, std::int32_t right, std::int32_t top, bool clockwise = true) {
    if (clockwise) {
      Add({P(left, bottom), P(left, top), P(right, top), P(right, bottom)});
    } else {
      Add({P(left, bottom), P(right, bottom), P(right, top), P(left, top)});
    }
  }

  StemsLinedUp LineUp(std::int32_t advance = kAdvance) {
    StemWork work;
    return LineUpStems(points, ends, kSize, advance, work);
  }

  std::vector<std::int32_t> Xs() const {
    std::vector<std::int32_t> xs;
    xs.reserve(points.size());
    for (const OutlinePoint& point : points) {
      xs.push_back(point.x);
    }
    return xs;
  }
};

TEST(FontStems, MovesAStemSoThatItsLeftEdgeIsOnAPixelBoundaryAndKeepsItsWidth) {
  for (const bool clockwise : {true, false}) {
    Outline outline;
    // 1.30 pixels in, and 2.45 pixels wide.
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

TEST(FontStems, MovesAStemThatIsHalfAPixelOutToTheLeft) {
  Outline outline;
  outline.Rectangle(96, 0, 253, 1024);
  EXPECT_TRUE(outline.LineUp().moved);
  EXPECT_EQ(outline.Xs(), (std::vector<std::int32_t>{64, 64, 221, 221}));
}

TEST(FontStems, LeavesAStemOnAPixelBoundaryWhereItIs) {
  Outline outline;
  outline.Rectangle(128, 0, 285, 1024);
  const StemsLinedUp lined = outline.LineUp();
  EXPECT_EQ(lined.stems, 1U);
  EXPECT_FALSE(lined.moved);
  EXPECT_EQ(outline.Xs(), (std::vector<std::int32_t>{128, 128, 285, 285}));
}

TEST(FontStems, MovesLaterStemsByTheirDistanceFromTheFirstAndPointsBetweenInProportion) {
  Outline outline;
  // The first stem is 3.06 pixels in, and moves 4 64ths left. The second is
  // 8.45 pixels after it, and moves to 8 pixels after it, 33 64ths left.
  // (Moving them right instead, 60 and 31, would move a stem further.)
  outline.Rectangle(196, 0, 353, 1024);
  outline.Rectangle(737, 0, 894, 1024);
  // Between them, a rectangle too short to be a stem: it spans 147 to 207 of
  // the 384 64ths from the first stem's right edge to the second's left edge.
  outline.Rectangle(500, 1100, 560, 1200);
  const StemsLinedUp lined = outline.LineUp();
  EXPECT_EQ(lined.stems, 2U);
  EXPECT_EQ(lined.left, -4);
  EXPECT_EQ(lined.right, -33);
  EXPECT_EQ(outline.Xs(), (std::vector<std::int32_t>{192, 192, 349, 349, 704, 704, 861, 861,
                                                     // -4 - 29 * 147 / 384 and -4 - 29 * 207 / 384.
                                                     485, 485, 540, 540}));
}

TEST(FontStems, KeepsTheSpaceBetweenTwoStemsWithinHalfAPixelOfTheFonts) {
  Outline outline;
  // The first stem is 30 64ths past a pixel edge, and the second is 4.06 pixels
  // after it. Moved each to its own nearest edge, 30 left and 30 right, they
  // would be 5 pixels apart. LineUpStems puts them 4 apart instead: the first
  // 30 left and the second 34.
  outline.Rectangle(30, 0, 100, 1024);
  outline.Rectangle(290, 0, 360, 1024);
  const StemsLinedUp lined = outline.LineUp();
  EXPECT_EQ(lined.stems, 2U);
  EXPECT_EQ(lined.left, -30);
  EXPECT_EQ(lined.right, -34);
  EXPECT_EQ(outline.Xs(), (std::vector<std::int32_t>{0, 0, 70, 70, 256, 256, 326, 326}));
}

TEST(FontStems, MovesPointsBeyondTheOutermostStemsWithThem) {
  Outline outline;
  outline.Rectangle(196, 0, 353, 1024);
  // A foot on the left, and one on the right.
  outline.Rectangle(100, 0, 180, 60);
  outline.Rectangle(400, 0, 500, 60);
  EXPECT_EQ(outline.LineUp().stems, 1U);
  EXPECT_EQ(outline.Xs(), (std::vector<std::int32_t>{192, 192, 349, 349, 96, 96, 176, 176, 396, 396, 496, 496}));
}

TEST(FontStems, FindsTheOtherSideOfAStemWhereItIsACurve) {
  // A straight right edge, as a d's stem has, and on the left a curve, the side
  // of the bowl. The curve comes nearest the stem at the middle, 20 64ths in
  // from its ends. The stem is narrowest there, from 326 to 470, and its left
  // edge moves to the pixel edge at 320, and everything else with it.
  Outline outline;
  outline.Add({P(306, 0), P(346, 512, PointKind::kQuadratic), P(306, 1024), P(470, 1024), P(470, 0)});
  const StemsLinedUp lined = outline.LineUp();
  EXPECT_EQ(lined.stems, 1U);
  EXPECT_EQ(outline.Xs(), (std::vector<std::int32_t>{300, 340, 300, 464, 464}));
}

TEST(FontStems, FindsTheStemBesideAnArmJoinedToItsMiddle) {
  // An arm that reaches out to the right halfway up, as an E's middle arm does.
  // Across the middle, the ink extends past a sixth of the em, and a quarter of
  // the way up or down, the ink is the stem's alone.
  Outline outline;
  outline.Add({P(100, 0), P(100, 1024), P(250, 1024), P(250, 560), P(900, 560), P(900, 480), P(250, 480), P(250, 0)});
  EXPECT_EQ(outline.LineUp().stems, 1U);
  EXPECT_EQ(outline.Xs(), (std::vector<std::int32_t>{128, 128, 278, 278, 928, 928, 278, 278}));
}

TEST(FontStems, ShiftsAGlyphAPixelBackIfItWouldReachPastItsAdvance) {
  // Lining up the stem would move it 28 64ths right, and a foot reaches to 9.84
  // pixels in a glyph whose advance is 10 pixels. At 10.28 pixels the foot
  // would reach into the next letter's space, so the whole glyph moves 36 left
  // instead, and the stem is still lined up.
  Outline outline;
  outline.Rectangle(100, 0, 250, 1024);
  outline.Rectangle(300, 0, 630, 60);
  const StemsLinedUp lined = outline.LineUp(640);
  EXPECT_EQ(lined.stems, 1U);
  EXPECT_TRUE(lined.moved);
  // Both sides moved as the stem did, and the pen's step includes that move.
  EXPECT_EQ(lined.left, -36);
  EXPECT_EQ(lined.right, -36);
  EXPECT_EQ(outline.Xs(), (std::vector<std::int32_t>{64, 64, 214, 214, 264, 264, 594, 594}));
}

TEST(FontStems, LeavesAGlyphAsItWasIfBothMovesReachIntoANeighborsSpace) {
  // As above, with a foot on the left as well, starting 10 64ths after the pen,
  // which a move of a pixel back would put before the pen.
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
  // With room on the right, LineUpStems lines up the stem where the glyph is.
  EXPECT_EQ(outline.LineUp(704).stems, 1U);
  EXPECT_EQ(outline.Xs(), (std::vector<std::int32_t>{128, 128, 278, 278, 328, 328, 658, 658, 38, 38, 108, 108}));
}

TEST(FontStems, CountsStemsThatOverlapHorizontallyAsOne) {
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
    // A round letter: a ring of quadratic control points only.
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

TEST(FontStems, LeavesAnOutlineWhoseContoursDoNotMatchItsPointsAsItIs) {
  Outline outline;
  outline.Rectangle(83, 0, 240, 1024);
  StemWork work;
  // The last contour ends after the last point, or before it; a contour ends
  // before it starts; and the outline has no contours.
  constexpr std::array<std::uint16_t, 1> kPastTheEnd = {5};
  constexpr std::array<std::uint16_t, 2> kShortOfTheEnd = {2, 1};
  constexpr std::array<std::uint16_t, 2> kBackward = {3, 3};
  EXPECT_EQ(LineUpStems(outline.points, kPastTheEnd, kSize, kAdvance, work).stems, 0U);
  EXPECT_EQ(LineUpStems(outline.points, kShortOfTheEnd, kSize, kAdvance, work).stems, 0U);
  EXPECT_EQ(LineUpStems(outline.points, kBackward, kSize, kAdvance, work).stems, 0U);
  EXPECT_EQ(LineUpStems(outline.points, {}, kSize, kAdvance, work).stems, 0U);
  // Its own contour, at a size of no pixels.
  EXPECT_EQ(LineUpStems(outline.points, outline.ends, 0, kAdvance, work).stems, 0U);
  EXPECT_EQ(outline.Xs(), (std::vector<std::int32_t>{83, 83, 240, 240}));
}

TEST(FontStems, LeavesAnOutlineWithACoordinateBeyondTheLargestAsItIs) {
  using bn::font_tool::kMostStemCoordinate;
  // A stem, and a second contour far above it.
  for (const bool beyond : {false, true}) {
    Outline outline;
    outline.Rectangle(83, 0, 240, 1024);
    const std::int32_t far = kMostStemCoordinate + (beyond ? 1 : 0);
    outline.Add({P(2000, 5000), P(2100, far), P(2200, 5000)});
    const StemsLinedUp lined = outline.LineUp();
    EXPECT_EQ(lined.stems, beyond ? 0U : 1U);
    EXPECT_EQ(lined.moved, !beyond);
    EXPECT_EQ(outline.points[0].x, beyond ? 83 : 64);
  }
  // The same holds on every side.
  for (const std::int32_t x : {-kMostStemCoordinate - 1, kMostStemCoordinate + 1}) {
    Outline outline;
    outline.Rectangle(83, 0, 240, 1024);
    outline.Add({P(2000, 5000), P(x, 5100), P(2200, 5000)});
    EXPECT_EQ(outline.LineUp().stems, 0U);
    EXPECT_EQ(outline.points[0].x, 83);
  }
  {
    Outline outline;
    outline.Rectangle(83, 0, 240, 1024);
    outline.Add({P(2000, -5000), P(2100, -kMostStemCoordinate - 1), P(2200, -5000)});
    EXPECT_EQ(outline.LineUp().stems, 0U);
    EXPECT_EQ(outline.points[0].x, 83);
  }
}

// What the comparisons with the reference have aligned.
struct Compared {
  std::size_t outlines = 0;
  std::size_t withStems = 0;
  std::size_t moved = 0;
};

// Aligns the stems of one outline with LineUpStems() and with the reference
// (support/font_stems_reference.h). Returns false if they move any point
// differently or report differently.
bool SameAsTheReference(const std::vector<OutlinePoint>& points, std::span<const std::uint16_t> ends,
                        std::uint16_t size, std::int32_t advance, StemWork& work, Compared& compared) {
  std::vector<OutlinePoint> expected = points;
  std::vector<OutlinePoint> actual = points;
  const StemsLinedUp expectedLined = LineUpStemsReference(expected, ends, size, advance);
  const StemsLinedUp actualLined = LineUpStems(actual, ends, size, advance, work);
  compared.outlines += 1;
  compared.withStems += expectedLined.stems > 0 ? 1 : 0;
  compared.moved += expectedLined.moved ? 1 : 0;
  if (expectedLined.stems != actualLined.stems || expectedLined.moved != actualLined.moved ||
      expectedLined.left != actualLined.left || expectedLined.right != actualLined.right) {
    return false;
  }
  for (std::size_t i = 0; i < points.size(); ++i) {
    if (expected[i].x != actual[i].x || expected[i].y != actual[i].y || expected[i].kind != actual[i].kind) {
      return false;
    }
  }
  return true;
}

TEST(FontStems, AlignsAStemAsTheReferenceDoesWhateverTheAdvanceWidth) {
  // The advance width limits how far the picture may reach, so the code
  // rounds it to a pixel, whatever it is.
  constexpr std::int32_t kLeast = std::numeric_limits<std::int32_t>::min();
  constexpr std::int32_t kMost = std::numeric_limits<std::int32_t>::max();
  StemWork work;
  Compared compared;
  for (const std::int32_t advance : {kLeast, kLeast + 1, -129, -128, -65, -64, -63, -1,  0,         1,    63,
                                     64,     127,        128,  191,  192, 255, 256, 257, kMost - 1, kMost}) {
    // A stem that moves left, and one that moves right, into another pixel
    // column, which a small advance width does not allow.
    for (const std::int32_t left : {96, 100}) {
      Outline outline;
      outline.Rectangle(left, 0, left + 150, 1024);
      EXPECT_TRUE(SameAsTheReference(outline.points, outline.ends, kSize, advance, work, compared))
          << "advance " << advance << ", stem at " << left;
    }
  }
  EXPECT_GT(compared.moved, 0U);
}

// The next number from `random`, less than `below`.
std::size_t Draw(std::mt19937& random, std::size_t below) { return static_cast<std::size_t>(random()) % below; }

// An outline made from `random` at `size` pixels to the em: up to four
// contours of points on and off the outline, many of them on a few shared
// columns, as the stems of a letter are. Returns its advance width.
std::int32_t RandomOutline(std::mt19937& random, std::uint16_t size, std::vector<OutlinePoint>& points,
                           std::vector<std::uint16_t>& ends) {
  points.clear();
  ends.clear();
  const std::int32_t em = 64 * std::int32_t{size};
  std::array<std::int32_t, 6> columns{};
  for (std::int32_t& column : columns) {
    const std::size_t drawn = Draw(random, static_cast<std::size_t>(em));
    column = static_cast<std::int32_t>(drawn) - (em / 8);
  }
  const std::size_t contours = 1 + Draw(random, 4);
  for (std::size_t c = 0; c < contours; ++c) {
    const std::size_t length = 1 + Draw(random, 24);
    for (std::size_t i = 0; i < length; ++i) {
      OutlinePoint point;
      const std::size_t column = Draw(random, 8);
      if (column < columns.size()) {
        const std::size_t across = Draw(random, 7);
        point.x = columns.at(column) + static_cast<std::int32_t>(across) - 3;
      } else {
        const std::size_t drawn = Draw(random, static_cast<std::size_t>(em));
        point.x = static_cast<std::int32_t>(drawn) - (em / 8);
      }
      const std::size_t height = Draw(random, static_cast<std::size_t>(em));
      point.y = static_cast<std::int32_t>(height) - (em / 4);
      const std::size_t kind = Draw(random, 10);
      point.kind = kind < 6 ? PointKind::kOn : kind < 9 ? PointKind::kQuadratic : PointKind::kCubic;
      points.push_back(point);
    }
    ends.push_back(static_cast<std::uint16_t>(points.size() - 1));
  }
  const std::size_t advance = Draw(random, static_cast<std::size_t>(em));
  return static_cast<std::int32_t>(advance);
}

TEST(FontStems, MovesOutlinesMadeAtRandomAsTheReferenceDoes) {
  constexpr std::size_t kOutlines = 20000;
  // NOLINTNEXTLINE(bugprone-random-generator-seed): the same outlines every run, so that a failure can be found again.
  std::mt19937 random(20261222);
  StemWork work;
  Compared compared;
  std::vector<OutlinePoint> points;
  std::vector<std::uint16_t> ends;
  for (std::size_t n = 0; n < kOutlines; ++n) {
    // Sizes that someone reads at, and, for one outline in eight, a size at
    // which the coordinates come close to the largest that the code aligns.
    const std::size_t large = Draw(random, 8);
    const std::size_t drawn = large == 0 ? 14000 + Draw(random, 2000) : 8 + Draw(random, 89);
    const auto size = static_cast<std::uint16_t>(drawn);
    const std::int32_t advance = RandomOutline(random, size, points, ends);
    if (!SameAsTheReference(points, ends, size, advance, work, compared)) {
      FAIL() << "outline " << n << ", at " << size << " pixels";
    }
  }
  // The comparison means something only if many of the outlines have stems.
  EXPECT_GT(compared.withStems, kOutlines / 10);
  EXPECT_GT(compared.moved, kOutlines / 10);
}

PointKind KindOf(unsigned char tag) {
  switch (FT_CURVE_TAG(tag)) {
    case FT_CURVE_TAG_CONIC:
      return PointKind::kQuadratic;
    case FT_CURVE_TAG_CUBIC:
      return PointKind::kCubic;
    default:
      return PointKind::kOn;
  }
}

// Compares the two alignments on every glyph of the font file at `path`, at
// each of `sizes`, loaded as the font builder loads it.
void CompareOnFont(const std::string& path, std::span<const std::uint16_t> sizes, Compared& compared) {
  FT_Library library = nullptr;
  ASSERT_EQ(FT_Init_FreeType(&library), 0);
  FT_Face face = nullptr;
  if (FT_New_Face(library, path.c_str(), 0, &face) != 0) {
    FT_Done_FreeType(library);
    FAIL() << "FreeType could not open " << path;
  }
  StemWork work;
  std::vector<OutlinePoint> points;
  for (const std::uint16_t size : sizes) {
    if (FT_Set_Pixel_Sizes(face, 0, size) != 0) {
      ADD_FAILURE() << path << ": FreeType could not set the size " << size;
      continue;
    }
    for (FT_Long index = 0; index < face->num_glyphs; ++index) {
      if (FT_Load_Glyph(face, static_cast<FT_UInt>(index), FT_LOAD_TARGET_LIGHT) != 0) {
        continue;
      }
      const FT_GlyphSlotRec* slot = face->glyph;
      const FT_Outline& outline = slot->outline;
      if (slot->format != FT_GLYPH_FORMAT_OUTLINE || outline.n_points == 0 || outline.n_contours == 0) {
        continue;
      }
      points.resize(static_cast<std::size_t>(outline.n_points));
      for (std::size_t i = 0; i < points.size(); ++i) {
        points[i] = OutlinePoint{.x = static_cast<std::int32_t>(outline.points[i].x),
                                 .y = static_cast<std::int32_t>(outline.points[i].y),
                                 .kind = KindOf(outline.tags[i])};
      }
      const std::span<const std::uint16_t> ends(outline.contours, static_cast<std::size_t>(outline.n_contours));
      if (!SameAsTheReference(points, ends, size, static_cast<std::int32_t>(slot->linearHoriAdvance / 1024), work,
                              compared)) {
        ADD_FAILURE() << path << ": glyph " << index << " at " << size << " pixels";
      }
    }
  }
  FT_Done_Face(face);
  FT_Done_FreeType(library);
}

TEST(FontStems, MovesEveryGlyphOfRealFontsAsTheReferenceDoes) {
  // The sizes of the ladder (presets/ladder.preset), and one far from them.
  constexpr std::array<std::uint16_t, 6> kSizes = {22, 26, 30, 34, 38, 61};
  Compared compared;
  CompareOnFont(std::string(BN_TEST_NOTO_DIR) + "/NotoSans-Regular.ttf", kSizes, compared);
  CompareOnFont(std::string(BN_TEST_NOTO_DIR) + "/NotoSerif-Italic.ttf", kSizes, compared);
  CompareOnFont(std::string(BN_COURIER_PRIME_DIR) + "/CourierPrime-Regular.ttf", kSizes, compared);
  EXPECT_GT(compared.outlines, 10000U);
  EXPECT_GT(compared.moved, 1000U);
}

}  // namespace
