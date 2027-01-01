#include "esp32/start_press.h"

#include <driver/gpio.h>
#include <gtest/gtest.h>

#include <cstdint>

#include "core/input.h"
#include "idf_model.h"
#include "power_fakes.h"

// Tests how the application's task confirms the press of Power that starts a
// board, before the panel's first refresh. power_on_hold_test.cpp tests
// hw/power_on_hold.h.

namespace bn::hw {
namespace {

namespace idf = test::idf;

constexpr gpio_num_t kKey = GPIO_NUM_8;

class StartPressTest : public ::testing::Test {
 protected:
  void SetUp() override {
    idf::Hw() = {};
    idf::Hw().pinLevel = [this](int pin) { return pin == kKey && keyDown; };
    power.external = false;
  }
  void TearDown() override {
    idf::Hw() = {};
    idf::StartByRestart();
  }

 public:
  // Makes the firmware's first check of the key, after the chip has run for
  // `ranUs`.
  void StartFromPowerOff(std::uint64_t ranUs) {
    chipStartedUs = idf::NowUs() - ranUs;
    idf::StartFromPowerOff(ranUs);
    press.Watch();
  }

  // Confirms the press, and returns how long that took.
  std::uint64_t ConfirmUs() {
    const std::uint64_t from = idf::NowUs();
    press.Confirm(power);
    return idf::NowUs() - from;
  }

  [[nodiscard]] std::uint64_t ChipRanUs() const { return idf::NowUs() - chipStartedUs; }

  StartPress press{kKey, 1};
  test::FakePower power;
  bool keyDown = true;
  std::uint64_t chipStartedUs = 0;
};

TEST_F(StartPressTest, WaitsUntilTheChipHasRunForAsLongAsAHoldTakes) {
  StartFromPowerOff(100'000);
  press.Confirm(power);
  EXPECT_GE(ChipRanUs(), core::kHoldUs);
  EXPECT_LE(ChipRanUs(), core::kHoldUs + 20'000);
  EXPECT_EQ(power.switchedOff, 0U);
}

TEST_F(StartPressTest, DoesNotWaitWhenTheBootloaderTookLongerThanAHold) {
  StartFromPowerOff(core::kHoldUs + 50'000);
  EXPECT_LT(ConfirmUs(), 1'000U);
  EXPECT_EQ(power.switchedOff, 0U);
}

TEST_F(StartPressTest, SwitchesTheDeviceOffWhenTheKeyComesUpTooSoon) {
  StartFromPowerOff(100'000);
  idf::After(200'000, [this] { keyDown = false; });
  press.Confirm(power);
  EXPECT_EQ(power.switchedOff, 1U);
}

TEST_F(StartPressTest, SwitchesOffAfterABumpEvenIfTheKeyIsDownAgain) {
  StartFromPowerOff(100'000);
  press.See(false, idf::NowUs());
  press.See(true, idf::NowUs());
  press.Confirm(power);
  EXPECT_EQ(power.switchedOff, 1U);
}

TEST_F(StartPressTest, StaysOnWhenAComputerThatStartedTheDeviceShowsItselfLate) {
  keyDown = false;
  StartFromPowerOff(100'000);
  idf::After(400'000, [this] { power.external = true; });
  press.Confirm(power);
  EXPECT_EQ(power.switchedOff, 0U);
}

TEST_F(StartPressTest, StaysOnWhenTheCableThatStartedTheDeviceIsPulledOutLater) {
  keyDown = false;
  power.external = true;
  StartFromPowerOff(100'000);
  press.Confirm(power);

  power.external = false;
  EXPECT_LT(ConfirmUs(), 1'000U);
  EXPECT_EQ(power.switchedOff, 0U);
}

TEST_F(StartPressTest, StaysOnWhenThePortCannotTellWhetherItIsOnTheBattery) {
  keyDown = false;
  power.batteryConfirmed = false;
  StartFromPowerOff(100'000);
  press.Confirm(power);
  EXPECT_EQ(power.switchedOff, 0U);
}

TEST_F(StartPressTest, IgnoresTheKeyOnceItHasBeenHeld) {
  StartFromPowerOff(100'000);
  press.Confirm(power);
  keyDown = false;
  press.See(false, idf::NowUs());
  EXPECT_LT(ConfirmUs(), 1'000U);
  EXPECT_EQ(power.switchedOff, 0U);
}

TEST_F(StartPressTest, DoesNothingAfterARestart) {
  keyDown = false;
  idf::StartByRestart();
  press.Watch();
  press.See(false, idf::NowUs());
  EXPECT_LT(ConfirmUs(), 1'000U);
  EXPECT_EQ(power.confirmations, 0U);
  EXPECT_EQ(power.switchedOff, 0U);
}

}  // namespace
}  // namespace bn::hw
