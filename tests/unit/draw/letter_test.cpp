#include "draw/letter.h"

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <vector>

#include "draw/fixed.h"
#include "draw/font.h"
#include "font_image.h"
#include "outline_image.h"

namespace {

using bn::draw::Fixed;
using bn::draw::kFixedOne;
using bn::draw::LetterMeasures;
using bn::draw::LetterPainter;
using bn::draw::LetterStatus;
using bn::draw::OutlineGlyph;
using bn::draw::PictureBytes;
using bn::test::BoxContour;
using bn::test::OutlineContour;
using bn::test::OutlineOf;
using bn::test::OutlinePoint;

constexpr Fixed Pixels(int pixels) { return pixels * kFixedOne; }

// A letter that LetterPainter drew.
struct Drawn {
  LetterStatus status = LetterStatus::kNotBegun;
  LetterMeasures measures;
  std::vector<int> ink;  // The level of each pixel, from 0 (paper) to 3.
  std::size_t stripRows = 0;
  std::size_t steps = 0;

  int At(int x, int y) const {
    return ink[(static_cast<std::size_t>(y) * measures.width) + static_cast<std::size_t>(x)];
  }
  int Sum() const {
    int sum = 0;
    for (const int level : ink) {
      sum += level;
    }
    return sum;
  }
};

// Draws an outline, with memory to fill `rows` rows at once of the widest
// letter.
Drawn Draw(const std::vector<std::uint8_t>& outline, std::uint16_t units, Fixed size, std::size_t rows = 16,
           std::uint16_t advance = 0) {
  std::vector<std::int16_t> cells(LetterPainter::CellsFor(255, rows));
  std::vector<std::uint8_t> gray(LetterPainter::GrayFor(255, rows));
  std::vector<std::uint8_t> picture(PictureBytes(255, 255), 0xFF);
  LetterPainter painter(cells, gray);
  const OutlineGlyph glyph{.index = 0, .advance = advance, .outline = outline};
  Drawn drawn;
  drawn.status = painter.Begin(glyph, units, size, picture);
  while (drawn.status == LetterStatus::kOk && painter.Step()) {
    ++drawn.steps;
  }
  drawn.status = painter.Status();
  drawn.measures = painter.Measures();
  drawn.stripRows = painter.StripRows();
  const std::size_t pixels = std::size_t{drawn.measures.width} * drawn.measures.height;
  drawn.ink.reserve(pixels);
  for (std::size_t i = 0; i < pixels; ++i) {
    drawn.ink.push_back(static_cast<int>((std::uint32_t{picture[i / 4]} >> (6U - ((i % 4) * 2))) & 3U));
  }
  return drawn;
}

TEST(LetterPainter, FillsABoxThatLiesOnWholePixelsWithFullInk) {
  // At 20 pixels per em, a square of half an em is ten pixels wide.
  const Drawn drawn = Draw(OutlineOf({BoxContour(0, 0, 500, 500)}), 1000, Pixels(20), 16, 600);
  ASSERT_EQ(drawn.status, LetterStatus::kOk);
  EXPECT_EQ(drawn.measures.width, 10);
  EXPECT_EQ(drawn.measures.height, 10);
  EXPECT_EQ(drawn.measures.left, 0);
  EXPECT_EQ(drawn.measures.top, 10);
  EXPECT_EQ(drawn.measures.advance, 48);  // 600 units are 12 pixels.
  EXPECT_EQ(drawn.Sum(), 300);
}

TEST(LetterPainter, PlacesThePictureRelativeToThePenAndTheBaseline) {
  // A pixel is 128 units. The box extends from one to four pixels right of the
  // pen, and from two pixels below the baseline to three above it.
  const Drawn drawn = Draw(OutlineOf({BoxContour(128, -256, 512, 384)}), 1024, Pixels(8));
  ASSERT_EQ(drawn.status, LetterStatus::kOk);
  EXPECT_EQ(drawn.measures.left, 1);
  EXPECT_EQ(drawn.measures.top, 3);
  EXPECT_EQ(drawn.measures.width, 3);
  EXPECT_EQ(drawn.measures.height, 5);
  EXPECT_EQ(drawn.Sum(), 45);
  // A box that begins left of the pen.
  const Drawn left = Draw(OutlineOf({BoxContour(-640, 0, 640, 200)}), 1024, Pixels(8));
  EXPECT_EQ(left.measures.left, -5);
  EXPECT_EQ(left.measures.width, 10);
  EXPECT_EQ(left.measures.top, 2);
  EXPECT_EQ(left.measures.height, 2);
}

TEST(LetterPainter, SetsEachPixelsInkToItsCoverageToTheNearestThird) {
  // The box is 2.25 pixels wide and 1.75 high. It covers a quarter of the third
  // column, and three quarters of the top row.
  const Drawn drawn = Draw(OutlineOf({BoxContour(0, 0, 225, 175)}), 1000, Pixels(10));
  ASSERT_EQ(drawn.status, LetterStatus::kOk);
  ASSERT_EQ(drawn.measures.width, 3);
  ASSERT_EQ(drawn.measures.height, 2);
  EXPECT_EQ(drawn.ink, (std::vector<int>{2, 2, 1, 3, 3, 1}));
}

TEST(LetterPainter, FollowsTheSizeToAFractionOfAPixel) {
  // At 20.5 pixels per em, 500 units are 10.25 pixels.
  const Drawn drawn = Draw(OutlineOf({BoxContour(0, 0, 500, 500)}), 1000, Pixels(20) + (kFixedOne / 2), 16, 500);
  ASSERT_EQ(drawn.status, LetterStatus::kOk);
  EXPECT_EQ(drawn.measures.width, 11);
  EXPECT_EQ(drawn.measures.height, 11);
  EXPECT_EQ(drawn.measures.advance, 41);
  EXPECT_EQ(drawn.At(10, 5), 1);
  EXPECT_EQ(drawn.At(5, 0), 1);
  EXPECT_EQ(drawn.At(5, 5), 3);
  // An em of 2,048 units.
  const Drawn other = Draw(OutlineOf({BoxContour(0, 0, 1024, 1024)}), 2048, Pixels(20));
  EXPECT_EQ(other.measures.width, 10);
  EXPECT_EQ(other.Sum(), 300);
}

// Returns the outline of a ring: a circle of four cubic curves, and a smaller
// one inside it in the opposite direction. If `hole` is 0, returns a disc.
std::vector<std::uint8_t> Ring(int radius, int hole) {
  const auto circle = [](int r, bool clockwise) {
    const int k = (r * 5523) / 10000;
    OutlineContour contour = {{r, 0, 0},  {r, k, 2},   {k, r, 2},   {0, r, 0},  {-k, r, 2}, {-r, k, 2},
                              {-r, 0, 0}, {-r, -k, 2}, {-k, -r, 2}, {0, -r, 0}, {k, -r, 2}, {r, -k, 2}};
    if (clockwise) {
      for (OutlinePoint& point : contour) {
        point.y = -point.y;
      }
    }
    return contour;
  };
  std::vector<OutlineContour> contours = {circle(radius, false)};
  if (hole != 0) {
    contours.push_back(circle(hole, true));
  }
  return OutlineOf(contours);
}

TEST(LetterPainter, FillsCurvesAsCurvesAndLeavesAHoleEmpty) {
  // A disc of 40 pixels has about as much ink as its area.
  const Drawn disc = Draw(Ring(500, 0), 1000, Pixels(40));
  ASSERT_EQ(disc.status, LetterStatus::kOk);
  EXPECT_EQ(disc.measures.width, 40);
  EXPECT_EQ(disc.measures.left, -20);
  EXPECT_EQ(disc.measures.top, 20);
  EXPECT_NEAR(disc.Sum() / 3.0, 3.14159 * 400.0, 12.0);
  EXPECT_EQ(disc.At(20, 20), 3);
  EXPECT_EQ(disc.At(0, 0), 0);
  // A hole half as wide removes a quarter of the ink.
  const Drawn ring = Draw(Ring(500, 250), 1000, Pixels(40));
  EXPECT_NEAR(ring.Sum() / 3.0, 3.14159 * 300.0, 12.0);
  EXPECT_EQ(ring.At(20, 20), 0);
  EXPECT_EQ(ring.At(3, 20), 3);
}

TEST(LetterPainter, DrawsTheSameHoweverManyRowsItFillsAtOnce) {
  const std::vector<std::uint8_t> outline = Ring(480, 300);
  const Fixed size = Pixels(97) + 1234;
  const Drawn whole = Draw(outline, 1000, size, 16);
  ASSERT_EQ(whole.status, LetterStatus::kOk);
  EXPECT_EQ(whole.stripRows, 16U);
  EXPECT_EQ(whole.steps, (whole.measures.height + 15U) / 16U - 1U);
  for (const std::size_t rows : {1U, 2U, 5U, 11U}) {
    const Drawn strips = Draw(outline, 1000, size, rows);
    ASSERT_EQ(strips.status, LetterStatus::kOk) << rows;
    // The memory is for a letter of 255 pixels, so this narrower letter has
    // more rows in a strip.
    EXPECT_GE(strips.stripRows, rows) << rows;
    EXPECT_EQ(strips.stripRows < 16U, rows < 11U) << rows;
    EXPECT_EQ(strips.steps > whole.steps, rows < 11U) << rows;
    EXPECT_EQ(strips.ink, whole.ink) << rows;
    EXPECT_EQ(strips.measures.width, whole.measures.width);
  }
}

TEST(LetterPainter, DrawsNothingOfAGlyphWithNothingToDraw) {
  const Drawn drawn = Draw({}, 1000, Pixels(100), 16, 250);
  EXPECT_EQ(drawn.status, LetterStatus::kOk);
  EXPECT_EQ(drawn.measures.width, 0);
  EXPECT_EQ(drawn.measures.height, 0);
  EXPECT_EQ(drawn.measures.advance, 100);
  EXPECT_EQ(drawn.steps, 0U);
  // A single point has no area. Its bitmap is a pixel wide, without ink.
  const Drawn point = Draw(OutlineOf({{{10, 10, 0}}}), 1000, Pixels(100));
  EXPECT_EQ(point.status, LetterStatus::kOk);
  EXPECT_EQ(point.measures.width, 1);
  EXPECT_EQ(point.Sum(), 0);
}

TEST(LetterPainter, ClearsThePictureItDrawsIntoAndNoMoreOfIt) {
  const std::vector<std::uint8_t> outline = OutlineOf({BoxContour(0, 0, 100, 100)});
  std::vector<std::int16_t> cells(LetterPainter::CellsFor(8, 4));
  std::vector<std::uint8_t> gray(LetterPainter::GrayFor(8, 4));
  std::vector<std::uint8_t> picture(8, 0xFF);
  LetterPainter painter(cells, gray);
  // A bitmap of 3 by 3 pixels has 18 bits, in three bytes.
  ASSERT_EQ(painter.Begin({.index = 0, .advance = 0, .outline = outline}, 100, Pixels(3), picture), LetterStatus::kOk);
  EXPECT_FALSE(painter.Step());
  EXPECT_EQ(painter.Status(), LetterStatus::kOk);
  EXPECT_EQ(picture, (std::vector<std::uint8_t>{0xFF, 0xFF, 0xC0, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF}));
  EXPECT_GT(painter.Lines(), 0U);
  EXPECT_GT(painter.CellsTouched(), 0U);
  EXPECT_GT(painter.PixelsVisited(), 0U);
}

TEST(LetterPainter, RejectsWhatItCannotDraw) {
  const std::vector<std::uint8_t> box = OutlineOf({BoxContour(0, 0, 500, 500)});
  EXPECT_EQ(Draw(box, 0, Pixels(20)).status, LetterStatus::kBadSize);
  EXPECT_EQ(Draw(box, 1000, 0).status, LetterStatus::kBadSize);
  EXPECT_EQ(Draw(box, 1000, -Pixels(20)).status, LetterStatus::kBadSize);
  EXPECT_EQ(Draw(box, 1000, LetterPainter::kMostSize + 1).status, LetterStatus::kBadSize);
  EXPECT_EQ(Draw(box, 1000, LetterPainter::kMostSize).status, LetterStatus::kTooLarge);
  // At 510 pixels per em, 500 units are 255 pixels, the largest size.
  EXPECT_EQ(Draw(box, 1000, Pixels(510)).status, LetterStatus::kOk);
  EXPECT_EQ(Draw(box, 1000, Pixels(510)).measures.height, 255);
  EXPECT_EQ(Draw(box, 1000, Pixels(512)).status, LetterStatus::kTooLarge);
  EXPECT_EQ(Draw(OutlineOf({BoxContour(0, 0, 500, 10)}), 1000, Pixels(512)).status, LetterStatus::kTooLarge);
  // The painter finds a truncated outline when it measures it, and a cubic
  // curve with one control point when it draws it.
  std::vector<std::uint8_t> cut = box;
  cut.pop_back();
  EXPECT_EQ(Draw(cut, 1000, Pixels(20)).status, LetterStatus::kDamaged);
  const Drawn curve = Draw(OutlineOf({{{0, 0, 0}, {500, 0, 0}, {500, 500, 2}, {0, 500, 0}}}), 1000, Pixels(20));
  EXPECT_EQ(curve.status, LetterStatus::kDamaged);

  // Each piece of memory is too small by one.
  std::vector<std::int16_t> cells(LetterPainter::CellsFor(10, 1));
  std::vector<std::uint8_t> gray(LetterPainter::GrayFor(10, 1));
  std::vector<std::uint8_t> picture(PictureBytes(10, 10));
  const OutlineGlyph glyph{.index = 0, .advance = 0, .outline = box};
  LetterPainter painter(cells, gray);
  EXPECT_EQ(painter.Status(), LetterStatus::kNotBegun);
  EXPECT_FALSE(painter.Step());
  EXPECT_EQ(painter.Begin(glyph, 1000, Pixels(20), std::span(picture).first(picture.size() - 1)),
            LetterStatus::kNoMemory);
  EXPECT_FALSE(painter.Step());
  ASSERT_EQ(painter.Begin(glyph, 1000, Pixels(20), picture), LetterStatus::kOk);
  EXPECT_EQ(painter.StripRows(), 1U);
  LetterPainter fewCells(std::span<std::int16_t>(cells).first(cells.size() - 1), gray);
  EXPECT_EQ(fewCells.Begin(glyph, 1000, Pixels(20), picture), LetterStatus::kNoMemory);
  LetterPainter littleGray(cells, std::span<std::uint8_t>(gray).first(gray.size() - 1));
  EXPECT_EQ(littleGray.Begin(glyph, 1000, Pixels(20), picture), LetterStatus::kNoMemory);
  EXPECT_EQ(LetterPainter::Measure({.index = 0, .advance = 600, .outline = box}, 1000, Pixels(512)),
            std::unexpected(LetterStatus::kTooLarge));
  EXPECT_EQ(LetterPainter::Measure({.index = 0, .advance = 0, .outline = cut}, 1000, Pixels(20)),
            std::unexpected(LetterStatus::kDamaged));
  const std::expected<LetterMeasures, LetterStatus> measures = LetterPainter::Measure(glyph, 1000, Pixels(20));
  ASSERT_TRUE(measures.has_value());
  EXPECT_EQ(measures->width, 10);
}

TEST(LetterPainter, ReportsAFacesCapitalHeightAndTheSizeThatProducesIt) {
  bn::test::ImageOutlines outlines;
  outlines.units = 1000;
  outlines.capHeight = 700;
  const std::vector<std::uint8_t> image =
      bn::test::WithOutlines(bn::test::FontImageBytes({bn::test::EmptyFace(0, 0)}), {outlines});
  bn::draw::FontImage fonts;
  ASSERT_EQ(fonts.Open(image), bn::draw::FontStatus::kOk);
  const bn::draw::OutlineFace face = fonts.OutlinesAt(0);
  // At 100 pixels per em, the capitals are 70 pixels high, or 4,480 64ths.
  EXPECT_EQ(LetterPainter::CapitalsAt(face, Pixels(100)), 4480U);
  EXPECT_EQ(LetterPainter::SizeForCapitals(face, 4480), Pixels(100));
  EXPECT_EQ(LetterPainter::SizeForCapitals(face, 64 * 21), Pixels(30));
  EXPECT_EQ(LetterPainter::SizeForCapitals(face, 64 * 100000), LetterPainter::kMostSize);
  EXPECT_EQ(LetterPainter::CapitalsAt(face, 0), 0U);
  EXPECT_EQ(LetterPainter::CapitalsAt(bn::draw::OutlineFace{}, Pixels(100)), 0U);
  EXPECT_EQ(LetterPainter::SizeForCapitals(bn::draw::OutlineFace{}, 4480), 0);
}

TEST(LetterStatus, HasANameForEachStatus) {
  EXPECT_STREQ(bn::draw::LetterStatusName(LetterStatus::kOk), "ok");
  EXPECT_STREQ(bn::draw::LetterStatusName(LetterStatus::kNotBegun), "not begun");
  EXPECT_STREQ(bn::draw::LetterStatusName(LetterStatus::kBadSize), "bad size");
  EXPECT_STREQ(bn::draw::LetterStatusName(LetterStatus::kDamaged), "damaged");
  EXPECT_STREQ(bn::draw::LetterStatusName(LetterStatus::kTooLarge), "too large");
  EXPECT_STREQ(bn::draw::LetterStatusName(LetterStatus::kNoMemory), "no memory");
}

}  // namespace
