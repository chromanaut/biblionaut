#include "draw/letter.h"

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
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

// A drawn letter: its measures, and its picture as a level of ink per pixel.
struct Drawn {
  LetterStatus status = LetterStatus::kNotBegun;
  LetterMeasures measures;
  std::vector<int> ink;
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

// Draws an outline with enough memory to fill `rows` rows at a time of a letter
// as wide as a letter can be.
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
  // A square half an em wide, at 20 pixels to an em of 1,000 units, is ten
  // pixels wide.
  const Drawn drawn = Draw(OutlineOf({BoxContour(0, 0, 500, 500)}), 1000, Pixels(20), 16, 600);
  ASSERT_EQ(drawn.status, LetterStatus::kOk);
  EXPECT_EQ(drawn.measures.width, 10);
  EXPECT_EQ(drawn.measures.height, 10);
  EXPECT_EQ(drawn.measures.left, 0);
  EXPECT_EQ(drawn.measures.top, 10);
  EXPECT_EQ(drawn.measures.advance, 48);  // 600 units are 12 pixels.
  EXPECT_EQ(drawn.Sum(), 300);
}

TEST(LetterPainter, PlacesThePictureFromThePenAndTheBaseline) {
  // The box runs from one pixel right of the pen to four, and from two pixels
  // below the baseline to three above it: at eight pixels to an em of 1,024
  // units, a pixel is 128 units.
  const Drawn drawn = Draw(OutlineOf({BoxContour(128, -256, 512, 384)}), 1024, Pixels(8));
  ASSERT_EQ(drawn.status, LetterStatus::kOk);
  EXPECT_EQ(drawn.measures.left, 1);
  EXPECT_EQ(drawn.measures.top, 3);
  EXPECT_EQ(drawn.measures.width, 3);
  EXPECT_EQ(drawn.measures.height, 5);
  EXPECT_EQ(drawn.Sum(), 45);
  // A box can also start left of the pen.
  const Drawn left = Draw(OutlineOf({BoxContour(-640, 0, 640, 200)}), 1024, Pixels(8));
  EXPECT_EQ(left.measures.left, -5);
  EXPECT_EQ(left.measures.width, 10);
  EXPECT_EQ(left.measures.top, 2);
  EXPECT_EQ(left.measures.height, 2);
}

TEST(LetterPainter, GivesAPixelAsMuchInkAsTheOutlineCoversOfItToTheNearestThird) {
  // Two pixels and a quarter wide, and one and three quarters high: the third
  // column is a quarter covered, and the top row three quarters.
  const Drawn drawn = Draw(OutlineOf({BoxContour(0, 0, 225, 175)}), 1000, Pixels(10));
  ASSERT_EQ(drawn.status, LetterStatus::kOk);
  ASSERT_EQ(drawn.measures.width, 3);
  ASSERT_EQ(drawn.measures.height, 2);
  EXPECT_EQ(drawn.ink, (std::vector<int>{2, 2, 1, 3, 3, 1}));
}

TEST(LetterPainter, GoesByTheSizeToAPartOfAPixel) {
  // 500 units at 20.5 pixels to the em are ten pixels and a quarter.
  const Drawn drawn = Draw(OutlineOf({BoxContour(0, 0, 500, 500)}), 1000, Pixels(20) + (kFixedOne / 2), 16, 500);
  ASSERT_EQ(drawn.status, LetterStatus::kOk);
  EXPECT_EQ(drawn.measures.width, 11);
  EXPECT_EQ(drawn.measures.height, 11);
  EXPECT_EQ(drawn.measures.advance, 41);
  EXPECT_EQ(drawn.At(10, 5), 1);
  EXPECT_EQ(drawn.At(5, 0), 1);
  EXPECT_EQ(drawn.At(5, 5), 3);
  // It also follows the font's units: here, an em of 2,048.
  const Drawn other = Draw(OutlineOf({BoxContour(0, 0, 1024, 1024)}), 2048, Pixels(20));
  EXPECT_EQ(other.measures.width, 10);
  EXPECT_EQ(other.Sum(), 300);
}

// Returns a ring: a round outline of four cubic curves, with a smaller one
// inside it that goes around the other way.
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
  // A disc 40 pixels across: its ink is close to its area.
  const Drawn disc = Draw(Ring(500, 0), 1000, Pixels(40));
  ASSERT_EQ(disc.status, LetterStatus::kOk);
  EXPECT_EQ(disc.measures.width, 40);
  EXPECT_EQ(disc.measures.left, -20);
  EXPECT_EQ(disc.measures.top, 20);
  EXPECT_NEAR(disc.Sum() / 3.0, 3.14159 * 400.0, 12.0);
  EXPECT_EQ(disc.At(20, 20), 3);
  EXPECT_EQ(disc.At(0, 0), 0);
  // A hole half as wide leaves a quarter less ink, and an empty middle.
  const Drawn ring = Draw(Ring(500, 250), 1000, Pixels(40));
  EXPECT_NEAR(ring.Sum() / 3.0, 3.14159 * 300.0, 12.0);
  EXPECT_EQ(ring.At(20, 20), 0);
  EXPECT_EQ(ring.At(3, 20), 3);
}

TEST(LetterPainter, ComesOutTheSameHoweverManyRowsAreFilledAtOnce) {
  const std::vector<std::uint8_t> outline = Ring(480, 300);
  const Fixed size = Pixels(97) + 1234;
  const Drawn whole = Draw(outline, 1000, size, 16);
  ASSERT_EQ(whole.status, LetterStatus::kOk);
  EXPECT_EQ(whole.stripRows, 16U);
  EXPECT_EQ(whole.steps, (whole.measures.height + 15U) / 16U - 1U);
  for (const std::size_t rows : {1U, 2U, 5U, 11U}) {
    const Drawn strips = Draw(outline, 1000, size, rows);
    ASSERT_EQ(strips.status, LetterStatus::kOk) << rows;
    // With memory for a letter 255 pixels wide, a narrower letter gets more
    // rows to a strip.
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
  // Nor does it draw anything of a glyph too small to reach a pixel's edge.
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
  // Three pixels square: 18 bits, in three bytes.
  ASSERT_EQ(painter.Begin({.index = 0, .advance = 0, .outline = outline}, 100, Pixels(3), picture), LetterStatus::kOk);
  EXPECT_FALSE(painter.Step());
  EXPECT_EQ(painter.Status(), LetterStatus::kOk);
  EXPECT_EQ(picture, (std::vector<std::uint8_t>{0xFF, 0xFF, 0xC0, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF}));
  EXPECT_GT(painter.Lines(), 0U);
  EXPECT_GT(painter.CellsTouched(), 0U);
  EXPECT_GT(painter.PixelsVisited(), 0U);
}

TEST(LetterPainter, RefusesWhatCannotBe) {
  const std::vector<std::uint8_t> box = OutlineOf({BoxContour(0, 0, 500, 500)});
  // No units to the em, and sizes that are not valid.
  EXPECT_EQ(Draw(box, 0, Pixels(20)).status, LetterStatus::kBadSize);
  EXPECT_EQ(Draw(box, 1000, 0).status, LetterStatus::kBadSize);
  EXPECT_EQ(Draw(box, 1000, -Pixels(20)).status, LetterStatus::kBadSize);
  EXPECT_EQ(Draw(box, 1000, LetterPainter::kMostSize + 1).status, LetterStatus::kBadSize);
  EXPECT_EQ(Draw(box, 1000, LetterPainter::kMostSize).status, LetterStatus::kTooLarge);
  // The largest picture is 255 pixels: 500 units fit at 510 pixels to the em,
  // but not at 512.
  EXPECT_EQ(Draw(box, 1000, Pixels(510)).status, LetterStatus::kOk);
  EXPECT_EQ(Draw(box, 1000, Pixels(510)).measures.height, 255);
  EXPECT_EQ(Draw(box, 1000, Pixels(512)).status, LetterStatus::kTooLarge);
  EXPECT_EQ(Draw(OutlineOf({BoxContour(0, 0, 500, 10)}), 1000, Pixels(512)).status, LetterStatus::kTooLarge);
  // Bytes that are not an outline: LetterPainter finds the damage while it
  // measures the outline, or while it passes the outline to the flattener.
  std::vector<std::uint8_t> cut = box;
  cut.pop_back();
  EXPECT_EQ(Draw(cut, 1000, Pixels(20)).status, LetterStatus::kDamaged);
  const Drawn curve = Draw(OutlineOf({{{0, 0, 0}, {500, 0, 0}, {500, 500, 2}, {0, 500, 0}}}), 1000, Pixels(20));
  EXPECT_EQ(curve.status, LetterStatus::kDamaged);

  // Too little memory: a picture too small, and too few cells or too little
  // gray for one row.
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
  // Measure() alone reports the same status for what it can detect.
  LetterMeasures measures;
  measures.advance = 7;
  measures.width = 7;
  EXPECT_EQ(LetterPainter::Measure({.index = 0, .advance = 600, .outline = box}, 1000, Pixels(512), measures),
            LetterStatus::kTooLarge);
  // Measure() sets the measures of a refused glyph to zero.
  EXPECT_EQ(measures.advance, 0);
  EXPECT_EQ(measures.width, 0);
  EXPECT_EQ(LetterPainter::Measure({.index = 0, .advance = 0, .outline = cut}, 1000, Pixels(20), measures),
            LetterStatus::kDamaged);
  EXPECT_EQ(LetterPainter::Measure(glyph, 1000, Pixels(20), measures), LetterStatus::kOk);
  EXPECT_EQ(measures.width, 10);
}

TEST(LetterPainter, SaysHowHighAFacesCapitalsAreAndTheSizeThatMakesThemSoHigh) {
  bn::test::ImageOutlines outlines;
  outlines.units = 1000;
  outlines.capHeight = 700;
  const std::vector<std::uint8_t> image =
      bn::test::WithOutlines(bn::test::FontImageBytes({bn::test::EmptyFace(0, 0)}), {outlines});
  bn::draw::FontImage fonts;
  ASSERT_EQ(fonts.Open(image), bn::draw::FontStatus::kOk);
  const bn::draw::OutlineFace face = fonts.OutlinesAt(0);
  // At 100 pixels to the em, 70 pixels: 4,480 64ths.
  EXPECT_EQ(LetterPainter::CapitalsAt(face, Pixels(100)), 4480U);
  EXPECT_EQ(LetterPainter::SizeForCapitals(face, 4480), Pixels(100));
  EXPECT_EQ(LetterPainter::SizeForCapitals(face, 64 * 21), Pixels(30));
  // SizeForCapitals returns at most the largest size, and both functions return
  // 0 for a face that does not record its capitals, or for no face.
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
