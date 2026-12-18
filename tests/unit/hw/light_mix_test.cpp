#include "hw/light_mix.h"

#include <gtest/gtest.h>

#include <cstdint>

#include "core/light.h"

namespace {

using bn::hw::LightDuties;
using bn::hw::MixLight;

// A duty of 204 at full current, as on the E-Ink 4 Plus.
constexpr std::uint32_t kFull = 204;

TEST(LightMix, LightsBothColorsAtTheLevelSetAtHalfWarmth) {
  EXPECT_EQ(MixLight(bn::core::kLightWhole, 50, kFull), (LightDuties{.cool = kFull, .warm = kFull}));
  EXPECT_EQ(MixLight(500, 50, kFull), (LightDuties{.cool = 102, .warm = 102}));
}

TEST(LightMix, LightsOneColorAloneAtEitherEnd) {
  EXPECT_EQ(MixLight(bn::core::kLightWhole, 0, kFull), (LightDuties{.cool = kFull, .warm = 0}));
  EXPECT_EQ(MixLight(bn::core::kLightWhole, bn::core::kWarmthMost, kFull), (LightDuties{.cool = 0, .warm = kFull}));
}

TEST(LightMix, DimsTheOtherColorTowardEitherEnd) {
  EXPECT_EQ(MixLight(bn::core::kLightWhole, 25, kFull), (LightDuties{.cool = kFull, .warm = 102}));
  EXPECT_EQ(MixLight(bn::core::kLightWhole, 75, kFull), (LightDuties{.cool = 102, .warm = kFull}));
}

TEST(LightMix, LeavesBothColorsDarkAtLevelZeroAndNeitherDarkAboveIt) {
  for (std::uint8_t warmth = 0; warmth <= bn::core::kWarmthMost; ++warmth) {
    EXPECT_EQ(MixLight(0, warmth, kFull), (LightDuties{})) << "at warmth " << int{warmth};
  }
  // A thousandth of the full current is a fifth of a step of the duty.
  EXPECT_EQ(MixLight(1, 50, kFull), (LightDuties{.cool = 1, .warm = 1}));
  // At a warmth of 1, the warm color has a share of 2 hundredths.
  EXPECT_EQ(MixLight(1, 1, kFull), (LightDuties{.cool = 1, .warm = 1}));
}

TEST(LightMix, TakesALevelAndAWarmthPastTheirEndsAsTheirEnds) {
  EXPECT_EQ(MixLight(5000, 200, kFull), MixLight(bn::core::kLightWhole, bn::core::kWarmthMost, kFull));
}

TEST(LightMix, NeverDimsAColorAsTheLevelRises) {
  for (std::uint8_t warmth = 0; warmth <= bn::core::kWarmthMost; warmth += 5) {
    LightDuties last;
    for (std::uint16_t level = 0; level <= bn::core::kLightWhole; ++level) {
      const LightDuties duties = MixLight(level, warmth, kFull);
      ASSERT_GE(duties.cool, last.cool) << "at level " << level << ", warmth " << int{warmth};
      ASSERT_GE(duties.warm, last.warm) << "at level " << level << ", warmth " << int{warmth};
      ASSERT_LE(duties.cool, kFull);
      ASSERT_LE(duties.warm, kFull);
      last = duties;
    }
  }
}

}  // namespace
