#include "eegoreada4/lm3630a.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

#include "core/light.h"

namespace {

using bn::hw::Lm3630a;
using Codes = Lm3630a::Codes;

TEST(Lm3630a, EncodesTheCurrentSharesAndTheRoundedSliderLevels) {
  EXPECT_EQ(Lm3630a::Mix(0, 80), Codes{});
  // At the warm end, a nominal current of 0.30 mA splits into 0.27 mA and 0.03
  // mA.
  EXPECT_EQ(Lm3630a::Mix(200, 100), (Codes{151, 72}));
  EXPECT_EQ(Lm3630a::Mix(200, 50), (Codes{129, 129}));
  EXPECT_EQ(Lm3630a::Mix(200, 0), (Codes{72, 151}));
  EXPECT_EQ(Lm3630a::Mix(20, 50), (Codes{47, 47}));
  EXPECT_EQ(Lm3630a::Mix(bn::core::LightAt(30), 50), (Codes{101, 101}));
  EXPECT_EQ(Lm3630a::Mix(bn::core::LightAt(50), 50), (Codes{137, 137}));
  EXPECT_EQ(Lm3630a::Mix(bn::core::LightAt(75), 50), (Codes{167, 167}));
  EXPECT_EQ(Lm3630a::Mix(1000, 50), (Codes{187, 187}));
  EXPECT_EQ(Lm3630a::Mix(2000, 200), Lm3630a::Mix(1000, 100));
}

double MilliAmps(std::uint8_t code) { return 5.0 * std::pow(0.85, 44.0 - (code + 1) * 44.0 / 256.0); }

TEST(Lm3630a, KeepsBothBanksLitAndSplitsTheCurrentAtEverySliderPosition) {
  for (std::uint8_t warmth = 0; warmth <= 100; ++warmth) {
    Codes last{};
    for (std::uint16_t level = 1; level <= 1000; ++level) {
      const Codes next = Lm3630a::Mix(level, warmth);
      ASSERT_GE(next.warm, 4);
      ASSERT_GE(next.cool, 4);
      ASSERT_GE(next.warm, last.warm);
      ASSERT_GE(next.cool, last.cool);
      const Codes opposite = Lm3630a::Mix(level, static_cast<std::uint8_t>(100 - warmth));
      ASSERT_EQ(next.warm, opposite.cool);
      const double total = MilliAmps(next.warm) + MilliAmps(next.cool);
      const double target = 1.5 * level / 1000.0;
      // Half a code is about 1.4%. Each bank also has a minimum current.
      const double warm = target * (0.1 + 0.008 * warmth);
      ASSERT_NEAR(MilliAmps(next.warm), std::max(warm, MilliAmps(4)), 0.015 * std::max(warm, MilliAmps(4)));
      ASSERT_NEAR(total, target, target * 0.015 + 2 * MilliAmps(4));
      last = next;
    }
  }
}

class Chip final : public Lm3630a::Port {
 public:
  bool Enable(bool high) noexcept override {
    enabled = high;
    if (high) {
      ++starts;
      regs = {};
      regs[0x1f] = 2;
      regs[0] = 0xc0;
      regs[1] = 0x18;
      regs[2] = 0x38;
      regs[5] = 31;
      regs[6] = 31;
    }
    return true;
  }

  bool Read(std::uint8_t reg, std::uint8_t& value) noexcept override {
    if (!enabled || !present || ++operations == failAt) {
      return false;
    }
    value = regs[reg];
    if (reg == 9 && !persistent) {
      regs[9] = 0;
    }
    return true;
  }

  bool Write(std::uint8_t reg, std::uint8_t value) noexcept override {
    if (!enabled || ++operations == failAt) {
      return false;
    }
    if (reg == 0 && value == 0) {
      regs[9] = wakeFlags;
      if (stuck) {
        return true;
      }
    }
    if (reg == 0 && value != 0) {
      unsafe = value != 6 || regs[3] < 4 || regs[4] < 4 || regs[5] != 0 || regs[6] != 0 || regs[11] != 0;
      first = {regs[3], regs[4]};
      firstWait = true;
      ++lit;
    }
    if (reg != ignore) {
      regs[reg] = value;
    }
    return true;
  }

  void Wait(unsigned) noexcept override {
    if (regs[0] == 6) {
      regs[9] |= firstWait ? rampFlags : lateFlags;
      firstWait = false;
    }
    if (trip && regs[0] == 6) {
      regs[11] = 3;
    }
  }

  std::array<std::uint8_t, 256> regs{};
  Codes first{};
  unsigned starts = 0;
  unsigned lit = 0;
  unsigned operations = 0;
  unsigned failAt = 0;
  std::uint8_t wakeFlags = 2;
  std::uint8_t rampFlags = 0;
  std::uint8_t lateFlags = 0;
  std::uint8_t ignore = 255;
  bool enabled = false;
  bool present = true;
  bool persistent = false;
  bool stuck = false;
  bool unsafe = false;
  bool trip = false;
  bool firstWait = false;
};

TEST(Lm3630a, ProbesWithoutLightingAndLeavesTheLiteOff) {
  Chip chip;
  Lm3630a light(chip);
  chip.present = false;
  EXPECT_FALSE(light.Probe());
  EXPECT_FALSE(chip.enabled);
  chip.present = true;
  EXPECT_TRUE(light.Probe());
  EXPECT_FALSE(chip.enabled);
  EXPECT_EQ(chip.lit, 0U);
}

TEST(Lm3630a, StartsBothBanksAtTheRequestedDimLevel) {
  Chip chip;
  Lm3630a light(chip);
  ASSERT_TRUE(light.Set(bn::core::kFirstLightLevel, 50));
  EXPECT_EQ(chip.first, (Codes{47, 47}));
  EXPECT_EQ(chip.regs[3], 47);
  EXPECT_EQ(chip.regs[4], 47);
  EXPECT_EQ(chip.lit, 1U);
  EXPECT_FALSE(chip.unsafe);
}

TEST(Lm3630a, ChangesColorsWithoutCyclingPowerAndTurnsOffWithoutTheBus) {
  Chip chip;
  Lm3630a light(chip);
  ASSERT_TRUE(light.Set(200, 100));
  ASSERT_TRUE(light.Set(200, 0));
  EXPECT_EQ(chip.regs[3], 72);
  EXPECT_EQ(chip.regs[4], 151);
  EXPECT_EQ(chip.starts, 1U);
  EXPECT_EQ(chip.lit, 1U);
  EXPECT_FALSE(chip.unsafe);
  chip.present = false;
  EXPECT_TRUE(light.Set(0, 50));
  EXPECT_FALSE(chip.enabled);
}

TEST(Lm3630a, RejectsStuckSleepRepeatedOvervoltageAndOtherWakeFlags) {
  Chip chip;
  Lm3630a light(chip);
  chip.stuck = true;
  EXPECT_FALSE(light.Set(200, 50));
  chip.stuck = false;
  chip.persistent = true;
  EXPECT_FALSE(light.Set(200, 50));
  chip.persistent = false;
  chip.wakeFlags = 6;
  EXPECT_FALSE(light.Set(200, 50));
  chip.wakeFlags = 0;
  chip.ignore = 5;
  EXPECT_FALSE(light.Set(200, 50));
  EXPECT_FALSE(chip.enabled);
  EXPECT_EQ(chip.lit, 0U);
}

TEST(Lm3630a, CutsPowerOnProtectionTripAndChecksAgainOnNextStart) {
  Chip chip;
  Lm3630a light(chip);
  chip.trip = true;
  EXPECT_FALSE(light.Set(20, 50));
  EXPECT_FALSE(chip.enabled);
  chip.trip = false;
  EXPECT_TRUE(light.Set(200, 50));
  EXPECT_EQ(chip.starts, 2U);
  chip.regs[9] = 2;
  EXPECT_FALSE(light.Set(200, 100));
  EXPECT_FALSE(chip.enabled);
}

TEST(Lm3630a, AcceptsOnlyTransientBoostEventsDuringStartup) {
  Chip chip;
  Lm3630a light(chip);
  ASSERT_TRUE(light.Set(bn::core::kFirstLightLevel, 50));
  ASSERT_TRUE(light.Set(0, 50));
  // On a quick restart the A4 can report both events on the first read.
  chip.rampFlags = 0x06;
  ASSERT_TRUE(light.Set(200, 0));
  EXPECT_EQ(chip.first, (Codes{72, 151}));
  EXPECT_EQ(chip.starts, 2U);
  EXPECT_EQ(chip.lit, 2U);
  EXPECT_FALSE(chip.unsafe);
  chip.regs[9] = 0x06;
  EXPECT_FALSE(light.Set(250, 50));
  EXPECT_FALSE(chip.enabled);
}

TEST(Lm3630a, CutsPowerOnPersistentOrRecurringStartupEvents) {
  Chip chip;
  Lm3630a light(chip);
  chip.wakeFlags = 0;
  chip.rampFlags = 0x06;
  chip.persistent = true;
  EXPECT_FALSE(light.Set(250, 50));
  EXPECT_FALSE(chip.enabled);
  chip.persistent = false;
  chip.lateFlags = 2;
  EXPECT_FALSE(light.Set(250, 50));
  EXPECT_FALSE(chip.enabled);
  EXPECT_EQ(chip.lit, 2U);
}

TEST(Lm3630a, RejectsEvenTransientThermalAndUnexpectedFlags) {
  Chip chip;
  Lm3630a light(chip);
  chip.rampFlags = 0x07;
  EXPECT_FALSE(light.Set(250, 50));
  EXPECT_FALSE(chip.enabled);
  chip.rampFlags = 0x08;
  EXPECT_FALSE(light.Set(250, 50));
  EXPECT_FALSE(chip.enabled);
  EXPECT_EQ(chip.lit, 2U);
}

TEST(Lm3630a, CutsPowerIfTheCoolBankAcknowledgesAWriteButKeepsItsOldCode) {
  Chip chip;
  Lm3630a light(chip);
  ASSERT_TRUE(light.Set(20, 50));
  chip.ignore = 4;
  EXPECT_FALSE(light.Set(250, 50));
  EXPECT_FALSE(chip.enabled);
  EXPECT_EQ(chip.regs[3], 137);
  EXPECT_EQ(chip.regs[4], 47);
}

TEST(Lm3630a, EveryBusErrorDuringStartupOrAdjustmentCutsPower) {
  Chip reference;
  Lm3630a good(reference);
  ASSERT_TRUE(good.Set(200, 50));
  ASSERT_TRUE(good.Set(200, 100));
  for (unsigned i = 1; i <= reference.operations; ++i) {
    Chip chip;
    chip.failAt = i;
    Lm3630a light(chip);
    EXPECT_FALSE(light.Set(200, 50) && light.Set(200, 100)) << i;
    EXPECT_FALSE(chip.enabled) << i;
    EXPECT_FALSE(chip.unsafe) << i;
  }
}

}  // namespace
