#include "settings/battery_level.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <optional>

namespace {

using bn::reader::BatteryLevel;
using Basis = bn::reader::BatteryLevel::Basis;

// A battery of 1,000 mAh whose voltage falls 10 mV for each tenth of its
// charge, from 4,100 mV full to 4,000 mV empty: easy to work out by hand.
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

  // Rounded to the nearest percent within a step of a different size.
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

  // 4,070 mV is 70%: 300 mAh used since full, whatever the gauge's count.
  level.Update(OnBattery(500, 4070));
  EXPECT_EQ(level.From(), Basis::kVoltage);
  EXPECT_EQ(level.Percent(), std::optional<std::uint8_t>{70});
  EXPECT_EQ(level.UsedMah(), 300U);

  // From then on the count decides, not the voltage.
  level.Update(OnBattery(600, 4090));
  EXPECT_EQ(level.Percent(), std::optional<std::uint8_t>{60});
  EXPECT_EQ(level.UsedMah(), 400U);
  // No more than a quarter of the capacity between two readings, as a
  // battery's current can move the count (a larger move is the gauge
  // clearing it).
  level.Update(OnBattery(850, 4040));
  level.Update(OnBattery(1100, 4010));
  level.Update(OnBattery(1195, 4000));
  EXPECT_EQ(level.Percent(), std::optional<std::uint8_t>{1});  // 5 mAh of 1,000 left: 0.5%, rounded up.
  level.Update(OnBattery(1300, 4000));
  EXPECT_EQ(level.Percent(), std::optional<std::uint8_t>{0});  // More used than the capacity: 0, not below.
  EXPECT_EQ(level.UsedMah(), 1100U);
}

TEST(BatteryLevel, IsFullWhenTheChargerReportsTheChargeDoneAndCountsFromThere) {
  BatteryLevel level(&kModel);
  level.Update(OnBattery(500, 4030));
  EXPECT_EQ(level.Percent(), std::optional<std::uint8_t>{30});

  // Charging raises the level by what the gauge counts back in.
  level.Update({.countedOutMah = 300, .millivolts = 4150, .charging = true, .chargeDone = false});
  EXPECT_EQ(level.Percent(), std::optional<std::uint8_t>{50});
  EXPECT_EQ(level.From(), Basis::kVoltage);

  // Done, with 120 mAh still counted out: the battery holds more than the
  // start from the voltage assumed, and the level is 100% from that count.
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
  // The gauge cleared its count: it counted the battery full by itself.
  level.Update(OnBattery(0, 4100));
  EXPECT_EQ(level.Percent(), std::optional<std::uint8_t>{100});
  level.Update(OnBattery(250, 4070));
  EXPECT_EQ(level.Percent(), std::optional<std::uint8_t>{75});
}

TEST(BatteryLevel, CountsTheBatteryFullAgainWhenTheGaugeClearsACountBelowZero) {
  // Full with the count below zero, as on a T5 whose gauge never counted its
  // battery full, and then a quarter of the charge used.
  BatteryLevel level(&kModel);
  level.Update({.countedOutMah = -1724, .millivolts = 4190, .charging = true, .chargeDone = true});
  level.Update(OnBattery(-1474, 4070));
  EXPECT_EQ(level.Percent(), std::optional<std::uint8_t>{75});

  // Charging, the gauge counts the battery full by itself and clears its
  // count, which moves it up by far more than charging could between two
  // readings, before the charger reports the charge done.
  level.Update({.countedOutMah = -1700, .millivolts = 4170, .charging = true, .chargeDone = false});
  EXPECT_EQ(level.Percent(), std::optional<std::uint8_t>{98});
  level.Update({.countedOutMah = 0, .millivolts = 4180, .charging = true, .chargeDone = false});
  EXPECT_EQ(level.Percent(), std::optional<std::uint8_t>{100});
  EXPECT_EQ(level.UsedMah(), 0U);

  // A move of a quarter of the capacity, and no more, is current.
  level.Update(OnBattery(250, 4070));
  EXPECT_EQ(level.Percent(), std::optional<std::uint8_t>{75});
  EXPECT_EQ(level.UsedMah(), 250U);
}

TEST(BatteryLevel, FollowsTheGaugesCountBelowZeroAndAcrossItsWraps) {
  // Full with the count below zero, as on a T5 whose gauge never counted
  // its battery full: the register read 63,812.
  BatteryLevel level(&kModel);
  level.Update({.countedOutMah = -1724, .millivolts = 4190, .charging = true, .chargeDone = true});
  level.Update(OnBattery(-1474, 4070));
  EXPECT_EQ(level.Percent(), std::optional<std::uint8_t>{75});

  // Full just below the top of the register: discharging wraps the count to
  // the bottom.
  BatteryLevel high(&kModel);
  high.Update({.countedOutMah = 32700, .millivolts = 4190, .charging = true, .chargeDone = true});
  high.Update(OnBattery(32767, 4090));
  EXPECT_EQ(high.Percent(), std::optional<std::uint8_t>{93});
  high.Update(OnBattery(-32768, 4090));
  EXPECT_EQ(high.Percent(), std::optional<std::uint8_t>{93});  // 68 mAh out, not 65,468 back in.
  high.Update(OnBattery(-32568, 4070));
  high.Update(OnBattery(-32368, 4050));
  EXPECT_EQ(high.Percent(), std::optional<std::uint8_t>{53});
  EXPECT_EQ(high.UsedMah(), 468U);

  // Charging back across the wrap the other way.
  high.Update({.countedOutMah = -32618, .millivolts = 4150, .charging = true, .chargeDone = false});
  high.Update({.countedOutMah = 32750, .millivolts = 4150, .charging = true, .chargeDone = false});
  EXPECT_EQ(high.Percent(), std::optional<std::uint8_t>{95});
}

TEST(BatteryLevel, IsFullWhenTheGaugeClearsItsCountWhileItChargesBeforeAnyLevel) {
  // A device whose port never reports the charge done: the gauge's own
  // reckoning is the first sign of a full battery.
  BatteryLevel level(&kModel);
  level.Update({.countedOutMah = 700, .millivolts = 4150, .charging = true, .chargeDone = false});
  level.Update({.countedOutMah = 450, .millivolts = 4170, .charging = true, .chargeDone = false});
  EXPECT_EQ(level.Percent(), std::nullopt);  // A quarter of the capacity: current.
  level.Update({.countedOutMah = 0, .millivolts = 4190, .charging = true, .chargeDone = false});
  EXPECT_EQ(level.Percent(), std::optional<std::uint8_t>{100});
  EXPECT_EQ(level.From(), Basis::kFull);
}

TEST(BatteryLevel, TakesACurrentIntoTheBatteryForCharging) {
  // An X3's port cannot tell that USB power is present.
  const bn::core::BatteryReading voltage{
      .ok = true, .calibrated = true, .millivolts = 4090, .least = 4090, .most = 4090};
  bn::core::BatteryCurrent current{.ok = true, .milliamps = 340, .countedOutMah = 200};
  BatteryLevel level(&kModel);
  level.Update(BatteryLevel::ReadingOf(voltage, current, std::nullopt, false, false));
  EXPECT_EQ(level.Percent(), std::nullopt);

  // Unplugged: the level starts from the voltage.
  current.milliamps = -20;
  level.Update(BatteryLevel::ReadingOf(voltage, current, std::nullopt, false, false));
  EXPECT_EQ(level.Percent(), std::optional<std::uint8_t>{90});
  EXPECT_TRUE(level.Counts());

  // USB power counts as charging whatever the current.
  const BatteryLevel::Reading onUsb = BatteryLevel::ReadingOf(voltage, current, std::nullopt, true, true);
  EXPECT_TRUE(onUsb.charging);
  EXPECT_TRUE(onUsb.chargeDone);
  EXPECT_EQ(onUsb.countedOutMah, std::optional<std::int16_t>{200});
  // A current that could not be read has no count, and says nothing of
  // charging.
  const BatteryLevel::Reading unread = BatteryLevel::ReadingOf(voltage, {}, 40, false, false);
  EXPECT_EQ(unread.countedOutMah, std::nullopt);
  EXPECT_EQ(unread.gaugePercent, std::optional<std::uint8_t>{40});
  EXPECT_EQ(unread.millivolts, 4090);
  EXPECT_FALSE(unread.charging);
}

// A reading of a device that has only the battery's voltage.
BatteryLevel::Reading VoltageOnly(std::uint16_t millivolts) { return {.millivolts = millivolts}; }

TEST(BatteryLevel, FollowsTheVoltageWhereNothingCountsTheCharge) {
  BatteryLevel level(&kModel);
  level.Update(VoltageOnly(4070));
  EXPECT_EQ(level.Percent(), std::optional<std::uint8_t>{70});
  EXPECT_EQ(level.From(), Basis::kVoltageAlone);
  EXPECT_FALSE(level.Counts());
  EXPECT_EQ(level.UsedMah(), 0U);

  // It falls with the median of the last five readings.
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
  // Two of five readings under load leave the median where it was.
  level.Update(VoltageOnly(4020));
  EXPECT_EQ(level.Percent(), std::optional<std::uint8_t>{70});
  level.Update(VoltageOnly(4020));
  EXPECT_EQ(level.Percent(), std::optional<std::uint8_t>{70});

  // A first reading under load gives a level that is too low, and the next
  // reading corrects it.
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
  // Up to 4 percent more is noise, or a lighter load.
  for (int i = 0; i < 10; ++i) {
    level.Update(VoltageOnly(4054));
  }
  EXPECT_EQ(level.Percent(), std::optional<std::uint8_t>{50});
  // 5 percent more is not.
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

  // Unplugged: the voltages from before the charge no longer count.
  level.Update(VoltageOnly(4090));
  EXPECT_EQ(level.Percent(), std::optional<std::uint8_t>{90});
  EXPECT_EQ(level.From(), Basis::kVoltageAlone);

  // Unplugged before the charge is done, the level starts afresh, higher
  // than before.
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
  // While the battery charges too, up and down as the gauge says.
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
