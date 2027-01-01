#include "settings/battery_level.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <optional>

namespace {

using bn::reader::BatteryLevel;
using Basis = bn::reader::BatteryLevel::Basis;

// A battery whose voltage falls 10 mV for each tenth of its charge, so that the
// expected values are easy to calculate: 1 mV is 1%, and 10 mAh is 1%.
constexpr bn::core::BatteryModel kModel = {
    .capacityMah = 1000,
    .millivoltsAtTenths = {4000, 4010, 4020, 4030, 4040, 4050, 4060, 4070, 4080, 4090, 4100},
};

BatteryLevel::Reading OnBattery(std::int16_t countedOutMah, std::uint16_t millivolts) {
  return {.countedOutMah = countedOutMah, .millivolts = millivolts, .charging = false, .chargeDone = false};
}

TEST(BatteryLevel, ReadsTheTableBetweenItsPointsAndStopsAtItsEnds) {
  EXPECT_EQ(BatteryLevel::PercentAtVoltage(kModel, 3000), 0);
  EXPECT_EQ(BatteryLevel::PercentAtVoltage(kModel, 4000), 0);
  EXPECT_EQ(BatteryLevel::PercentAtVoltage(kModel, 4001), 1);
  EXPECT_EQ(BatteryLevel::PercentAtVoltage(kModel, 4055), 55);
  EXPECT_EQ(BatteryLevel::PercentAtVoltage(kModel, 4090), 90);
  EXPECT_EQ(BatteryLevel::PercentAtVoltage(kModel, 4099), 99);
  EXPECT_EQ(BatteryLevel::PercentAtVoltage(kModel, 4100), 100);
  EXPECT_EQ(BatteryLevel::PercentAtVoltage(kModel, 4200), 100);

  // The steps of this table differ in size. The level rounds to the nearest
  // percent.
  constexpr bn::core::BatteryModel kUneven = {
      .capacityMah = 1000,
      .millivoltsAtTenths = {3400, 3480, 3540, 3580, 3600, 3640, 3700, 3780, 3860, 3960, 4100},
  };
  EXPECT_EQ(BatteryLevel::PercentAtVoltage(kUneven, 3445), 6);   // 45 of 80 mV: 5.625.
  EXPECT_EQ(BatteryLevel::PercentAtVoltage(kUneven, 3450), 6);   // 50 of 80 mV: 6.25.
  EXPECT_EQ(BatteryLevel::PercentAtVoltage(kUneven, 3590), 35);  // 10 of 20 mV: 5.
  EXPECT_EQ(BatteryLevel::PercentAtVoltage(kUneven, 4030), 95);  // 70 of 140 mV: 5.
}

TEST(BatteryLevel, StartsFromTheVoltageAndCountsDownFromThere) {
  BatteryLevel level(&kModel);
  EXPECT_EQ(level.Percent(), std::nullopt);
  EXPECT_EQ(level.From(), Basis::kNone);

  // 4,070 mV is 70%, so 300 mAh are used. The gauge's count does not matter
  // yet.
  level.Update(OnBattery(500, 4070));
  EXPECT_EQ(level.From(), Basis::kVoltage);
  EXPECT_EQ(level.Percent(), std::optional<std::uint8_t>{70});
  EXPECT_EQ(level.UsedMah(), 300U);

  // From here on, the level follows the count, not the voltage.
  level.Update(OnBattery(600, 4090));
  EXPECT_EQ(level.Percent(), std::optional<std::uint8_t>{60});
  EXPECT_EQ(level.UsedMah(), 400U);
  // Each step is at most a quarter of the capacity. A larger step would mean
  // that the gauge has cleared its count.
  level.Update(OnBattery(850, 4040));
  level.Update(OnBattery(1100, 4010));
  level.Update(OnBattery(1195, 4000));
  EXPECT_EQ(level.Percent(), std::optional<std::uint8_t>{1});  // 5 mAh of 1,000 left: 0.5%, rounded up.
  level.Update(OnBattery(1300, 4000));
  EXPECT_EQ(level.Percent(), std::optional<std::uint8_t>{0});  // More than the capacity is used.
  EXPECT_EQ(level.UsedMah(), 1100U);
}

TEST(BatteryLevel, IsFullWhenTheChargerReportsTheChargeDoneAndCountsFromThere) {
  BatteryLevel level(&kModel);
  level.Update(OnBattery(500, 4030));
  EXPECT_EQ(level.Percent(), std::optional<std::uint8_t>{30});

  // The gauge counts 200 mAh back in.
  level.Update({.countedOutMah = 300, .millivolts = 4150, .charging = true, .chargeDone = false});
  EXPECT_EQ(level.Percent(), std::optional<std::uint8_t>{50});
  EXPECT_EQ(level.From(), Basis::kVoltage);

  // The charge is done at a count of 120, so the estimate from the voltage was
  // wrong. The level is 100% from this count.
  level.Update({.countedOutMah = 120, .millivolts = 4180, .charging = true, .chargeDone = true});
  EXPECT_EQ(level.From(), Basis::kFull);
  EXPECT_EQ(level.Percent(), std::optional<std::uint8_t>{100});
  EXPECT_EQ(level.UsedMah(), 0U);
  level.Update(OnBattery(370, 4060));
  EXPECT_EQ(level.Percent(), std::optional<std::uint8_t>{75});
  EXPECT_EQ(level.From(), Basis::kFull);
}

TEST(BatteryLevel, HasNoLevelWhileChargingUntilTheChargeIsDoneOrThePowerGoes) {
  BatteryLevel charging(&kModel);
  charging.Update({.countedOutMah = 800, .millivolts = 4150, .charging = true, .chargeDone = false});
  EXPECT_EQ(charging.Percent(), std::nullopt);
  EXPECT_EQ(charging.From(), Basis::kNone);
  charging.Update({.countedOutMah = 0, .millivolts = 4190, .charging = true, .chargeDone = true});
  EXPECT_EQ(charging.Percent(), std::optional<std::uint8_t>{100});

  BatteryLevel unplugged(&kModel);
  unplugged.Update({.countedOutMah = 800, .millivolts = 4150, .charging = true, .chargeDone = false});
  unplugged.Update(OnBattery(800, 4080));
  EXPECT_EQ(unplugged.Percent(), std::optional<std::uint8_t>{80});
}

TEST(BatteryLevel, CountsTheBatteryFullAgainWhenTheGaugeCountsLessOutThanAtFull) {
  BatteryLevel level(&kModel);
  level.Update({.countedOutMah = 400, .millivolts = 4190, .charging = true, .chargeDone = true});
  level.Update(OnBattery(600, 4080));
  EXPECT_EQ(level.Percent(), std::optional<std::uint8_t>{80});
  // The gauge considers the battery full, and clears its count.
  level.Update(OnBattery(0, 4100));
  EXPECT_EQ(level.Percent(), std::optional<std::uint8_t>{100});
  level.Update(OnBattery(250, 4070));
  EXPECT_EQ(level.Percent(), std::optional<std::uint8_t>{75});
}

TEST(BatteryLevel, CountsTheBatteryFullAgainWhenTheGaugeClearsACountBelowZero) {
  // The battery is full at a count below zero, as on a T5, whose gauge never
  // considers its battery full. Then a quarter of the charge is used.
  BatteryLevel level(&kModel);
  level.Update({.countedOutMah = -1724, .millivolts = 4190, .charging = true, .chargeDone = true});
  level.Update(OnBattery(-1474, 4070));
  EXPECT_EQ(level.Percent(), std::optional<std::uint8_t>{75});

  // The gauge clears its count before the charger reports that the charge is
  // done.
  level.Update({.countedOutMah = -1700, .millivolts = 4170, .charging = true, .chargeDone = false});
  EXPECT_EQ(level.Percent(), std::optional<std::uint8_t>{98});
  level.Update({.countedOutMah = 0, .millivolts = 4180, .charging = true, .chargeDone = false});
  EXPECT_EQ(level.Percent(), std::optional<std::uint8_t>{100});
  EXPECT_EQ(level.UsedMah(), 0U);

  // A step of exactly a quarter of the capacity is current.
  level.Update(OnBattery(250, 4070));
  EXPECT_EQ(level.Percent(), std::optional<std::uint8_t>{75});
  EXPECT_EQ(level.UsedMah(), 250U);
}

TEST(BatteryLevel, FollowsTheGaugesCountBelowZeroAndAcrossItsWraps) {
  // The register of a T5 had 63,812, which is -1,724 as a signed number.
  BatteryLevel level(&kModel);
  level.Update({.countedOutMah = -1724, .millivolts = 4190, .charging = true, .chargeDone = true});
  level.Update(OnBattery(-1474, 4070));
  EXPECT_EQ(level.Percent(), std::optional<std::uint8_t>{75});

  // The battery is full just below the highest count, so the count wraps.
  BatteryLevel high(&kModel);
  high.Update({.countedOutMah = 32700, .millivolts = 4190, .charging = true, .chargeDone = true});
  high.Update(OnBattery(32767, 4090));
  EXPECT_EQ(high.Percent(), std::optional<std::uint8_t>{93});
  high.Update(OnBattery(-32768, 4090));
  EXPECT_EQ(high.Percent(), std::optional<std::uint8_t>{93});  // 68 mAh are used.
  high.Update(OnBattery(-32568, 4070));
  high.Update(OnBattery(-32368, 4050));
  EXPECT_EQ(high.Percent(), std::optional<std::uint8_t>{53});
  EXPECT_EQ(high.UsedMah(), 468U);

  // While the battery charges, the count wraps in the other direction.
  high.Update({.countedOutMah = -32618, .millivolts = 4150, .charging = true, .chargeDone = false});
  high.Update({.countedOutMah = 32750, .millivolts = 4150, .charging = true, .chargeDone = false});
  EXPECT_EQ(high.Percent(), std::optional<std::uint8_t>{95});
}

TEST(BatteryLevel, IsFullWhenTheGaugeClearsItsCountWhileItChargesBeforeAnyLevel) {
  // The port of this device never reports that the charge is done.
  BatteryLevel level(&kModel);
  level.Update({.countedOutMah = 700, .millivolts = 4150, .charging = true, .chargeDone = false});
  level.Update({.countedOutMah = 450, .millivolts = 4170, .charging = true, .chargeDone = false});
  EXPECT_EQ(level.Percent(), std::nullopt);  // A quarter of the capacity is current.
  level.Update({.countedOutMah = 0, .millivolts = 4190, .charging = true, .chargeDone = false});
  EXPECT_EQ(level.Percent(), std::optional<std::uint8_t>{100});
  EXPECT_EQ(level.From(), Basis::kFull);
}

TEST(BatteryLevel, TakesACurrentIntoTheBatteryForCharging) {
  // The port of an X3 cannot detect USB power.
  const bn::core::BatteryReading voltage{
      .ok = true, .calibrated = true, .millivolts = 4090, .least = 4090, .most = 4090};
  bn::core::BatteryCurrent current{.ok = true, .milliamps = 340, .countedOutMah = 200};
  BatteryLevel level(&kModel);
  level.Update(BatteryLevel::ReadingOf(voltage, current, std::nullopt, false, false));
  EXPECT_EQ(level.Percent(), std::nullopt);

  // After the reader unplugs the device, the level starts from the voltage.
  current.milliamps = -20;
  level.Update(BatteryLevel::ReadingOf(voltage, current, std::nullopt, false, false));
  EXPECT_EQ(level.Percent(), std::optional<std::uint8_t>{90});
  EXPECT_TRUE(level.Counts());

  // USB power counts as charging, even if the current is negative.
  const BatteryLevel::Reading onUsb = BatteryLevel::ReadingOf(voltage, current, std::nullopt, true, true);
  EXPECT_TRUE(onUsb.charging);
  EXPECT_TRUE(onUsb.chargeDone);
  EXPECT_EQ(onUsb.countedOutMah, std::optional<std::int16_t>{200});
  // If the port could not read the current, there is no count.
  const BatteryLevel::Reading unread = BatteryLevel::ReadingOf(voltage, {}, 40, false, false);
  EXPECT_EQ(unread.countedOutMah, std::nullopt);
  EXPECT_EQ(unread.gaugePercent, std::optional<std::uint8_t>{40});
  EXPECT_EQ(unread.millivolts, 4090);
  EXPECT_FALSE(unread.charging);
}

// Returns a reading from a device without a gauge.
BatteryLevel::Reading VoltageOnly(std::uint16_t millivolts) { return {.millivolts = millivolts}; }

TEST(BatteryLevel, FollowsTheVoltageWhereNothingCountsTheCharge) {
  BatteryLevel level(&kModel);
  level.Update(VoltageOnly(4070));
  EXPECT_EQ(level.Percent(), std::optional<std::uint8_t>{70});
  EXPECT_EQ(level.From(), Basis::kVoltageAlone);
  EXPECT_FALSE(level.Counts());
  EXPECT_EQ(level.UsedMah(), 0U);

  // The level falls with the median of the last five readings.
  for (int i = 0; i < 2; ++i) {
    level.Update(VoltageOnly(4060));
  }
  EXPECT_EQ(level.Percent(), std::optional<std::uint8_t>{60});
  for (int i = 0; i < 5; ++i) {
    level.Update(VoltageOnly(4000));
  }
  EXPECT_EQ(level.Percent(), std::optional<std::uint8_t>{0});
}

TEST(BatteryLevel, IgnoresAMomentOfHeavyLoadWhereItFollowsTheVoltage) {
  BatteryLevel level(&kModel);
  for (int i = 0; i < 3; ++i) {
    level.Update(VoltageOnly(4070));
  }
  // Two of five readings under load do not change the median.
  level.Update(VoltageOnly(4020));
  EXPECT_EQ(level.Percent(), std::optional<std::uint8_t>{70});
  level.Update(VoltageOnly(4020));
  EXPECT_EQ(level.Percent(), std::optional<std::uint8_t>{70});

  // The first reading is under load, so the level is too low until the next
  // one.
  BatteryLevel busy(&kModel);
  busy.Update(VoltageOnly(4020));
  EXPECT_EQ(busy.Percent(), std::optional<std::uint8_t>{20});
  busy.Update(VoltageOnly(4070));
  EXPECT_EQ(busy.Percent(), std::optional<std::uint8_t>{70});
}

TEST(BatteryLevel, DoesNotRiseWithTheNoiseOfTheVoltage) {
  BatteryLevel level(&kModel);
  for (int i = 0; i < 5; ++i) {
    level.Update(VoltageOnly(4050));
  }
  EXPECT_EQ(level.Percent(), std::optional<std::uint8_t>{50});
  // A rise of 4 percent can be noise, or a lighter load.
  for (int i = 0; i < 10; ++i) {
    level.Update(VoltageOnly(4054));
  }
  EXPECT_EQ(level.Percent(), std::optional<std::uint8_t>{50});
  // A rise of 5 percent counts.
  for (int i = 0; i < 3; ++i) {
    level.Update(VoltageOnly(4055));
  }
  EXPECT_EQ(level.Percent(), std::optional<std::uint8_t>{55});
}

TEST(BatteryLevel, HasNoLevelFromAVoltageThatIsChargingAndIsFullOnceTheChargeIsDone) {
  BatteryLevel level(&kModel);
  level.Update(VoltageOnly(4030));
  EXPECT_EQ(level.Percent(), std::optional<std::uint8_t>{30});
  level.Update({.millivolts = 4095, .charging = true});
  EXPECT_EQ(level.Percent(), std::nullopt);
  EXPECT_EQ(level.From(), Basis::kNone);
  level.Update({.millivolts = 4098, .charging = true, .chargeDone = true});
  EXPECT_EQ(level.Percent(), std::optional<std::uint8_t>{100});
  EXPECT_EQ(level.From(), Basis::kFull);

  // After the reader unplugs the device, the voltages from before the charge do
  // not count.
  level.Update(VoltageOnly(4090));
  EXPECT_EQ(level.Percent(), std::optional<std::uint8_t>{90});
  EXPECT_EQ(level.From(), Basis::kVoltageAlone);

  // The reader unplugs the device before the charge is done. The level starts
  // again, even though it rises by less than 5 percent.
  level.Update({.millivolts = 4096, .charging = true});
  level.Update(VoltageOnly(4093));
  EXPECT_EQ(level.Percent(), std::optional<std::uint8_t>{93});
}

TEST(BatteryLevel, IsTheGaugesPercentageWhereTheGaugeWorksOneOut) {
  BatteryLevel level(&kModel);
  level.Update({.gaugePercent = 64, .millivolts = 4000});
  EXPECT_EQ(level.Percent(), std::optional<std::uint8_t>{64});
  EXPECT_EQ(level.From(), Basis::kGauge);
  EXPECT_FALSE(level.Counts());
  // The level also follows the gauge while the battery charges.
  level.Update({.gaugePercent = 65, .millivolts = 4095, .charging = true});
  EXPECT_EQ(level.Percent(), std::optional<std::uint8_t>{65});
  level.Update({.gaugePercent = 250, .millivolts = 4095, .charging = true});
  EXPECT_EQ(level.Percent(), std::optional<std::uint8_t>{100});
}

TEST(BatteryLevel, KeepsAGaugesLevelWhenTheGaugeDoesNotAnswer) {
  BatteryLevel gauge(&kModel);
  gauge.Update({.gaugePercent = 64, .millivolts = 4000});
  gauge.Update(VoltageOnly(4090));
  EXPECT_EQ(gauge.Percent(), std::optional<std::uint8_t>{64});
  EXPECT_EQ(gauge.From(), Basis::kGauge);

  BatteryLevel counted(&kModel);
  counted.Update(OnBattery(500, 4070));
  counted.Update(VoltageOnly(4000));
  EXPECT_EQ(counted.Percent(), std::optional<std::uint8_t>{70});
  EXPECT_EQ(counted.From(), Basis::kVoltage);
  counted.Update(OnBattery(600, 4060));
  EXPECT_EQ(counted.Percent(), std::optional<std::uint8_t>{60});
}

TEST(BatteryLevel, BeginsToCountOnceAGaugeThatWasSilentAnswers) {
  BatteryLevel level(&kModel);
  level.Update(VoltageOnly(4070));
  EXPECT_EQ(level.From(), Basis::kVoltageAlone);
  level.Update(OnBattery(500, 4060));
  EXPECT_EQ(level.From(), Basis::kVoltage);
  EXPECT_EQ(level.Percent(), std::optional<std::uint8_t>{60});
  level.Update(OnBattery(550, 4060));
  EXPECT_EQ(level.Percent(), std::optional<std::uint8_t>{55});
}

TEST(BatteryLevel, NeverHasALevelWithoutAModel) {
  BatteryLevel none(nullptr);
  none.Update({.countedOutMah = 0, .millivolts = 4190, .charging = true, .chargeDone = true});
  none.Update(OnBattery(100, 4000));
  EXPECT_EQ(none.Percent(), std::nullopt);
  EXPECT_EQ(none.From(), Basis::kNone);

  constexpr bn::core::BatteryModel kNoCapacity = {};
  BatteryLevel empty(&kNoCapacity);
  empty.Update(OnBattery(100, 4000));
  EXPECT_EQ(empty.Percent(), std::nullopt);
}

}  // namespace
