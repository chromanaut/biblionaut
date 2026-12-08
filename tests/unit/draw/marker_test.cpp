#include "draw/marker.h"

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <vector>

#include "draw/font.h"

namespace {

using bn::draw::MarkerShape;
using bn::draw::PaintMarker;
using bn::draw::PictureBytes;

// Returns a picture's ink, row by row, from 0 to 3 for each pixel.
std::vector<int> Ink(MarkerShape shape, std::uint8_t width, std::uint8_t height) {
  std::vector<std::uint8_t> picture(PictureBytes(width, height) + 4, 0xFF);
  EXPECT_TRUE(PaintMarker(shape, width, height, picture));
  // PaintMarker writes nothing past the picture's own bytes.
  for (std::size_t i = PictureBytes(width, height); i < picture.size(); ++i) {
    EXPECT_EQ(picture[i], 0xFF);
  }
  std::vector<int> ink;
  ink.reserve(std::size_t{width} * height);
  for (std::size_t pixel = 0; pixel < std::size_t{width} * height; ++pixel) {
    const unsigned byte = picture[(2 * pixel) / 8];
    ink.push_back(static_cast<int>((byte >> (6U - ((2 * pixel) % 8))) & 3U));
  }
  return ink;
}

TEST(Marker, ASquareIsTheWholeBoxAllInk) {
  EXPECT_EQ(Ink(MarkerShape::kSquare, 3, 2), (std::vector<int>{3, 3, 3, 3, 3, 3}));
}

TEST(Marker, ADiscIsInkInItsMiddleAndPaperAtTheCornersOfItsBox) {
  const std::vector<int> ink = Ink(MarkerShape::kDisc, 9, 9);
  EXPECT_EQ(ink[(4 * 9) + 4], 3);
  for (const std::size_t corner : {std::size_t{0}, std::size_t{8}, std::size_t{72}, std::size_t{80}}) {
    EXPECT_EQ(ink[corner], 0) << corner;
  }
  // Its edge is shaded: a pixel that the circle cuts through is neither ink nor
  // paper.
  EXPECT_GT(ink[2], 0);
  EXPECT_LT(ink[2], 3);
  // The disc is the same when mirrored across its diagonal, and when turned
  // upside down.
  for (std::size_t y = 0; y < 9; ++y) {
    for (std::size_t x = 0; x < 9; ++x) {
      EXPECT_EQ(ink[(y * 9) + x], ink[(x * 9) + y]);
      EXPECT_EQ(ink[(y * 9) + x], ink[((8 - y) * 9) + x]);
    }
  }
}

TEST(Marker, ACircleIsARingAFifthOfItsWidthWideWithPaperInItsMiddle) {
  const std::vector<int> ring = Ink(MarkerShape::kCircle, 10, 10);
  const std::vector<int> disc = Ink(MarkerShape::kDisc, 10, 10);
  // The ring is two pixels wide: its middle is paper, and at its edge its
  // pixels match the disc's.
  EXPECT_EQ(ring[(4 * 10) + 4], 0);
  EXPECT_EQ(ring[(4 * 10) + 5], 0);
  EXPECT_EQ(ring[(5 * 10) + 0], disc[(5 * 10) + 0]);
  EXPECT_EQ(ring[(5 * 10) + 1], 3);
  EXPECT_EQ(ring[(5 * 10) + 3], 0);
  // A small circle is not a disc: its ring is at least a pixel wide.
  const std::vector<int> small = Ink(MarkerShape::kCircle, 4, 4);
  EXPECT_NE(small, Ink(MarkerShape::kDisc, 4, 4));
}

TEST(Marker, ADiscInANonSquareBoxIsCenteredAndAsWideAsItsNarrowerSide) {
  const std::vector<int> ink = Ink(MarkerShape::kDisc, 9, 5);
  // The columns outside the middle five are paper.
  for (std::size_t y = 0; y < 5; ++y) {
    for (const std::size_t x : {0U, 1U, 7U, 8U}) {
      EXPECT_EQ(ink[(y * 9) + x], 0) << x << "," << y;
    }
  }
  EXPECT_EQ(ink[(2 * 9) + 4], 3);
}

TEST(Marker, DrawsNothingInAnEmptyBoxOrTooFewBytes) {
  std::vector<std::uint8_t> picture(128, 0xAA);
  EXPECT_FALSE(PaintMarker(MarkerShape::kDisc, 0, 5, picture));
  EXPECT_FALSE(PaintMarker(MarkerShape::kSquare, 5, 0, picture));
  EXPECT_FALSE(PaintMarker(MarkerShape::kCircle, 20, 20, std::span(picture).first(PictureBytes(20, 20) - 1)));
  for (const std::uint8_t byte : picture) {
    EXPECT_EQ(byte, 0xAA);
  }
}

}  // namespace
