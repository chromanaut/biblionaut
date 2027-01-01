#include "core/light.h"

#include <gtest/gtest.h>

#include <cstdint>

namespace {

using bn::core::kLightMost;
using bn::core::kLightWhole;
using bn::core::LightAt;
using bn::core::LightPosition;

TEST(Light, MapsAPositionToTheSquareOfItsShareOfTheMost) {
  EXPECT_EQ(LightAt(0), 0);
  EXPECT_EQ(LightAt(10), 10);   // 1%.
  EXPECT_EQ(LightAt(50), 250);  // 25%.
  EXPECT_EQ(LightAt(71), 504);
  EXPECT_EQ(LightAt(kLightMost), kLightWhole);
  EXPECT_EQ(LightAt(kLightMost + 1), kLightWhole);
  EXPECT_EQ(LightAt(255), kLightWhole);
}

TEST(Light, LeavesTheLightOnAtEveryPositionAboveZeroAndNeverDimmerAtAHigherOne) {
  for (std::uint32_t position = 1; position <= kLightMost; ++position) {
    EXPECT_GE(LightAt(static_cast<std::uint8_t>(position)), 1) << "position " << position;
    EXPECT_GE(LightAt(static_cast<std::uint8_t>(position)), LightAt(static_cast<std::uint8_t>(position - 1)))
        << "position " << position;
  }
  // The dimmest positions share the lowest level.
  EXPECT_EQ(LightAt(1), 1);
  EXPECT_EQ(LightAt(3), 1);
  EXPECT_EQ(LightAt(4), 2);
}

TEST(Light, FindsThePositionOfALightAndTheLowestOfThoseThatGiveIt) {
  EXPECT_EQ(LightPosition(0), 0);
  EXPECT_EQ(LightPosition(1), 1);  // Positions 1 to 3 all give 1.
  EXPECT_EQ(LightPosition(10), 10);
  EXPECT_EQ(LightPosition(250), 50);
  EXPECT_EQ(LightPosition(kLightWhole), kLightMost);
  EXPECT_EQ(LightPosition(65535), kLightMost);
  // -DBN_T5_LIGHT=30 sets the T5's light to 300 thousandths, between position
  // 54 (292) and position 55 (303).
  EXPECT_EQ(LightPosition(300), 55);
  // LightPosition() is the exact inverse of LightAt() above the dimmest
  // positions.
  for (std::uint32_t position = 4; position <= kLightMost; ++position) {
    EXPECT_EQ(LightPosition(LightAt(static_cast<std::uint8_t>(position))), position);
  }
}

}  // namespace
