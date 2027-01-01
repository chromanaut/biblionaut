#include <gtest/gtest.h>

#include <vector>

#include "metalio4plus/panel_lines.h"
#include "parts/tps65185.h"

namespace {

using bn::hw::kMotor;
using bn::hw::kTpsLines;
using bn::hw::kTpsPowerUp;
using bn::hw::kTpsVcomControl;
using bn::hw::kTpsWakeUp;
using bn::hw::Tps65185;
namespace metalio4plus = bn::hw::metalio4plus;

// A model of the expander's port 0, whose lines the board lowers. It loses the
// next `refusals` changes.
struct Port {
  unsigned high = 0xFFU;
  unsigned refusals = 0;
  unsigned waits = 0;
  // The lines that were high during each wait for the rails to fall.
  std::vector<unsigned> beforeSleep;

  bool Lower(unsigned lines) {
    if (refusals > 0) {
      --refusals;
      return false;
    }
    high &= ~lines;
    return true;
  }

  bool HoldPanelOff(bool awake) {
    return metalio4plus::HoldPanelOff(
        awake, [this](unsigned lines) { return Lower(lines); }, [this] { ++waits; },
        [this] { beforeSleep.push_back(high); });
  }
};

constexpr unsigned kOthers = 0xFFU & ~(kTpsLines | kMotor);

TEST(Metalio4PlusPanelLines, PutsThePowerChipToSleepAtStartAfterItsRailsHaveHadTheirTime) {
  Port port;
  EXPECT_TRUE(port.HoldPanelOff(true));
  EXPECT_EQ(port.high, kOthers);
  EXPECT_EQ(port.beforeSleep, (std::vector<unsigned>{kOthers | kTpsWakeUp}));

  Port asleep;
  asleep.high = kOthers | kMotor;
  EXPECT_TRUE(asleep.HoldPanelOff(false));
  EXPECT_EQ(asleep.high, kOthers);
  EXPECT_TRUE(asleep.beforeSleep.empty());
}

TEST(Metalio4PlusPanelLines, LowersThemAtStartThroughRefusedChanges) {
  constexpr unsigned kTries = Tps65185::kLowerTries;
  ASSERT_GE(kTries, 2U) << "one lost change must not leave the voltages up";
  for (unsigned refusals = 1; refusals < 2 * kTries; ++refusals) {
    Port port;
    port.refusals = refusals;
    EXPECT_TRUE(port.HoldPanelOff(true)) << refusals;
    EXPECT_EQ(port.high, kOthers) << refusals;
  }
  Port dead;
  dead.refusals = 1000;
  EXPECT_FALSE(dead.HoldPanelOff(true));
}

TEST(Metalio4PlusPanelLines, LowersThemBeforeTheBoardSleepsThroughRefusedChanges) {
  constexpr unsigned kTries = Tps65185::kLowerTries;
  ASSERT_GE(kTries, 2U) << "one lost change must not leave the voltages up";
  for (unsigned refusals = 0; refusals <= kTries; ++refusals) {
    Port port;
    port.refusals = refusals;
    const bool low =
        metalio4plus::LowerPanelLines([&port](unsigned lines) { return port.Lower(lines); }, [&port] { ++port.waits; });
    EXPECT_EQ(low, refusals < kTries) << refusals;
    EXPECT_EQ((port.high & kTpsLines) == 0, low) << refusals;
    EXPECT_EQ(port.waits, refusals < kTries ? refusals : kTries - 1) << refusals;
    // This step does not change the motor's line or the others. A later step of
    // parking the board sets them.
    EXPECT_EQ(port.high | kTpsLines, 0xFFU);
  }
}

TEST(Metalio4PlusPanelLines, RaisesNeitherThePowerChipNorTheMotorAsTheBoardWakes) {
  EXPECT_EQ(metalio4plus::OutputsAfterSleep(0xFF), kOthers);
  EXPECT_EQ(metalio4plus::OutputsAfterSleep(kTpsWakeUp | kTpsPowerUp | kTpsVcomControl | 0x20U), 0x20);
  // The expander pulls its inputs up, so the power chip's lines must stay
  // outputs.
  EXPECT_EQ(metalio4plus::ConfigurationAfterSleep(0xFF), 0xF8);
  EXPECT_EQ(metalio4plus::ConfigurationAfterSleep(0x80), 0x80);
}

}  // namespace
