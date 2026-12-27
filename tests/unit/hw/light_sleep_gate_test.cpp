#include "metalio4plus/light_sleep_gate.h"

#include <gtest/gtest.h>

#include <cstdint>

#include "hw/usb_supply.h"

namespace {

using bn::hw::LightSleepGate;
using bn::hw::Supply;

constexpr std::int64_t kGiveUpUs = LightSleepGate::kGiveUpUs;

TEST(LightSleepGate, LetsTheChipSleepAtOnceOnlyOnTheBattery) {
  LightSleepGate gate;
  EXPECT_FALSE(gate.MaySleep(Supply::kUsb, 0));
  EXPECT_FALSE(gate.MaySleep(Supply::kUnknown, 1));
  EXPECT_TRUE(gate.MaySleep(Supply::kBattery, 2));
}

TEST(LightSleepGate, LetsTheChipSleepOnceEveryAnswerHasFailedForASecond) {
  LightSleepGate gate;
  EXPECT_FALSE(gate.MaySleep(Supply::kUnknown, 100));
  EXPECT_FALSE(gate.MaySleep(Supply::kUnknown, 100 + kGiveUpUs - 1));
  EXPECT_TRUE(gate.MaySleep(Supply::kUnknown, 100 + kGiveUpUs));
}

TEST(LightSleepGate, CountsTheFailuresFromTheBeginningAfterAnAnswer) {
  LightSleepGate gate;
  EXPECT_FALSE(gate.MaySleep(Supply::kUnknown, 0));
  EXPECT_FALSE(gate.MaySleep(Supply::kUsb, kGiveUpUs - 1));
  EXPECT_FALSE(gate.MaySleep(Supply::kUnknown, kGiveUpUs));
  EXPECT_FALSE(gate.MaySleep(Supply::kUnknown, (2 * kGiveUpUs) - 1));
}

TEST(LightSleepGate, DoesNotCountTheTimeAsleepAsFailures) {
  LightSleepGate gate;
  EXPECT_FALSE(gate.MaySleep(Supply::kUnknown, 0));
  EXPECT_TRUE(gate.MaySleep(Supply::kUnknown, kGiveUpUs));
  gate.Slept();
  EXPECT_FALSE(gate.MaySleep(Supply::kUnknown, 100 * kGiveUpUs));
}

}  // namespace
