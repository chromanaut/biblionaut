#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <limits>

#include "esp32/bring_up.h"
#include "idf_model.h"
#include "metalio4plus/board.h"
#include "metalio4plus/touch_sleep.h"
#include "parts/tca9555.h"

// Tests how the E-Ink 4 Plus's code puts the touch controller into hibernation
// and wakes it, over a model of the controller and of the expander, whose P12
// resets the controller. idf_model.h replaces ESP-IDF.

namespace bn::hw {
namespace {

namespace idf = test::idf;

constexpr std::uint8_t kExpander = 0x20;
constexpr std::uint8_t kOutputs1 = 0x03;
constexpr std::uint8_t kConfiguration1 = 0x07;
constexpr unsigned kReset = 0x04U;
constexpr std::uint8_t kPowerMode = 0xA5;
constexpr std::uint8_t kHibernate = 0x03;

constexpr std::uint64_t kTickUs = 10'000;
// The shortest reset that the datasheet allows, and the time after a reset
// until the device's controller returned its chip ID.
constexpr std::uint64_t kShortestResetUs = 5'000;
constexpr std::uint64_t kStartsInUs = 1'580'000;
constexpr std::uint64_t kNever = std::numeric_limits<std::uint64_t>::max();

class Metalio4PlusTouchSleepTest : public ::testing::Test {
 protected:
  void SetUp() override {
    idf::Hw().i2cWrite = [this](std::uint8_t reg, std::uint8_t value) { return Write(reg, value); };
    idf::Hw().i2cRead = [this](std::uint8_t reg, std::uint8_t& value) { return Read(reg, value); };
    ASSERT_TRUE(expander.Start(nullptr, kExpander));
  }
  void TearDown() override { idf::Hw() = {}; }

 public:
  // Returns whether the expander drives the reset line low. The line is pulled
  // up while it is an input.
  bool InReset() const { return (registers[kConfiguration1] & kReset) == 0 && (registers[kOutputs1] & kReset) == 0; }

  bool Write(std::uint8_t reg, std::uint8_t value) {
    if (idf::I2cAddress() == kExpander) {
      if (changesLeft == 0) {
        return false;
      }
      --changesLeft;
      const bool was = InReset();
      registers.at(reg) = value;
      if (!was && InReset()) {
        resetFromUs = idf::NowUs();
        ++resets;
      } else if (was && !InReset()) {
        shortestResetUs = std::min(shortestResetUs, idf::NowUs() - resetFromUs);
        if (idf::NowUs() - resetFromUs >= kShortestResetUs) {
          answersFromUs = idf::NowUs() + startsInUs;
          answersUntilUs = kNever;
        }
      }
      return true;
    }
    if (idf::I2cAddress() != metalio4plus::kTouch || reg != kPowerMode || value != kHibernate || !takesCommands) {
      return false;
    }
    answersUntilUs = idf::NowUs() + stopsInUs;
    return true;
  }

  bool Read(std::uint8_t reg, std::uint8_t& value) const {
    if (idf::I2cAddress() == kExpander) {
      value = registers.at(reg);
      return true;
    }
    if (idf::I2cAddress() != metalio4plus::kTouch || InReset() || idf::NowUs() >= answersUntilUs) {
      return false;
    }
    // Until the controller has started, it acknowledges its address but does
    // not return its chip ID.
    value = reg == metalio4plus::kTouchChipId && idf::NowUs() >= answersFromUs ? metalio4plus::kFt6336uId : 0;
    return true;
  }

  // Waits until `us` after the next tick.
  static void WaitUntilAfterTick(std::uint64_t us) { idf::WaitUs(kTickUs - (idf::NowUs() % kTickUs) + us); }

  // The expander's registers, with the device's values: every line of port 1 is
  // an input, and the output bit of the reset line is high.
  std::array<std::uint8_t, 8> registers = {0x80, 0xA7, 0x00, 0xA7, 0x00, 0x00, 0xF0, 0xFF};
  unsigned changesLeft = 1000;  // How many more writes the expander accepts.
  std::uint64_t resetFromUs = 0;
  std::uint64_t shortestResetUs = kNever;
  int resets = 0;

  std::uint64_t startsInUs = kStartsInUs;
  std::uint64_t stopsInUs = 14'000;
  std::uint64_t answersFromUs = 0;
  std::uint64_t answersUntilUs = kNever;
  bool takesCommands = true;

  Tca9555 expander;
};

TEST_F(Metalio4PlusTouchSleepTest, ResetsTheControllerForAtLeastItsShortestResetWhereverTheTickIs) {
  for (std::uint64_t afterTickUs = 500; afterTickUs < kTickUs; afterTickUs += 1'000) {
    WaitUntilAfterTick(afterTickUs);
    EXPECT_TRUE(metalio4plus::ResetTouch(expander));
  }
  EXPECT_EQ(resets, 10);
  EXPECT_GE(shortestResetUs, kShortestResetUs);
}

TEST_F(Metalio4PlusTouchSleepTest, WakesTheControllerWithoutWaitingForItToStart) {
  answersUntilUs = 0;  // The controller is in hibernation.
  const std::uint64_t from = idf::NowUs();
  EXPECT_TRUE(metalio4plus::ResetTouch(expander));
  EXPECT_LE(idf::NowUs() - from, 3 * kTickUs);

  // The controller starts by itself, and the code does not reset it again.
  idf::WaitUs(kStartsInUs);
  std::uint8_t id = 0;
  ASSERT_TRUE(ReadI2cPart(nullptr, metalio4plus::kTouch, metalio4plus::kTouchChipId, &id, 1));
  EXPECT_EQ(id, metalio4plus::kFt6336uId);
  EXPECT_EQ(resets, 1);
}

TEST_F(Metalio4PlusTouchSleepTest, PutsTheResetLineBackAsItWas) {
  const auto before = registers;
  EXPECT_TRUE(metalio4plus::ResetTouch(expander));
  EXPECT_EQ(registers, before);

  registers[kConfiguration1] = static_cast<std::uint8_t>(registers[kConfiguration1] & ~kReset);
  const auto driven = registers;
  EXPECT_TRUE(metalio4plus::ResetTouch(expander));
  EXPECT_EQ(registers, driven);
}

TEST_F(Metalio4PlusTouchSleepTest, ReportsAnExpanderThatRefusesTheReset) {
  changesLeft = 0;
  EXPECT_FALSE(metalio4plus::ResetTouch(expander));
  EXPECT_EQ(resets, 0);
  changesLeft = 2;  // The line goes low, and the expander loses the change that raises it.
  EXPECT_FALSE(metalio4plus::ResetTouch(expander));
}

TEST_F(Metalio4PlusTouchSleepTest, PutsAControllerThatAnswersIntoHibernationWithoutAReset) {
  ParkedBoard park;
  metalio4plus::HibernateTouch(nullptr, expander, park);
  EXPECT_EQ(park.touch, TouchPark::kAsleep);
  EXPECT_EQ(resets, 0);
  EXPECT_EQ(park.touchUpMs, 0);
  EXPECT_GE(park.touchDownMs, 14);
  EXPECT_LE(park.touchDownMs, 24);
}

TEST_F(Metalio4PlusTouchSleepTest, WaitsForAControllerThatItHadToResetBeforeItsHibernation) {
  answersUntilUs = 0;
  ParkedBoard park;
  metalio4plus::HibernateTouch(nullptr, expander, park);
  EXPECT_EQ(park.touch, TouchPark::kAsleep);
  EXPECT_EQ(resets, 1);
  EXPECT_GE(park.touchUpMs, 1580);
  EXPECT_LE(park.touchUpMs, 1590);
}

TEST_F(Metalio4PlusTouchSleepTest, GivesUpOnAControllerThatDoesNotDoAsItIsTold) {
  answersUntilUs = 0;
  startsInUs = kNever / 2;
  ParkedBoard silent;
  const std::uint64_t from = idf::NowUs();
  metalio4plus::HibernateTouch(nullptr, expander, silent);
  EXPECT_EQ(silent.touch, TouchPark::kNoAnswer);
  EXPECT_LE(idf::NowUs() - from, 2'600'000U);

  answersFromUs = 0;
  answersUntilUs = kNever;
  takesCommands = false;
  ParkedBoard refused;
  metalio4plus::HibernateTouch(nullptr, expander, refused);
  EXPECT_EQ(refused.touch, TouchPark::kRefused);

  takesCommands = true;
  stopsInUs = 1'000'000;
  ParkedBoard awake;
  metalio4plus::HibernateTouch(nullptr, expander, awake);
  EXPECT_EQ(awake.touch, TouchPark::kStillAnswers);
}

}  // namespace
}  // namespace bn::hw
