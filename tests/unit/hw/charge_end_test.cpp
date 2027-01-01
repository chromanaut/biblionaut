#include "hw/charge_end.h"

#include <gtest/gtest.h>

#include <cstdint>

namespace {

using bn::hw::ChargeEnd;

constexpr std::uint64_t kSecond = 1'000'000;
constexpr std::uint16_t kFull = 4050;

TEST(ChargeEnd, IsDoneAfterAFullBatteryHasRestedForTenSeconds) {
  ChargeEnd end(kFull);
  EXPECT_FALSE(end.Done());
  // While the battery charges, a high voltage alone does not end the charge.
  EXPECT_FALSE(end.Update(false, 4190, 1 * kSecond));
  EXPECT_FALSE(end.Update(true, 4180, 2 * kSecond));
  EXPECT_FALSE(end.Update(true, 4180, 12 * kSecond - 1));
  EXPECT_TRUE(end.Update(true, 4180, 12 * kSecond));
  EXPECT_TRUE(end.Done());
}

TEST(ChargeEnd, NeedsNoMoreThanTwoReadingsHoweverFarApart) {
  ChargeEnd end(kFull);
  EXPECT_FALSE(end.Update(true, 4100, 5 * kSecond));
  EXPECT_TRUE(end.Update(true, 4100, 65 * kSecond));
}

TEST(ChargeEnd, BeginsAgainWhenTheBatteryDoesNotRest) {
  ChargeEnd end(kFull);
  EXPECT_FALSE(end.Update(true, 4100, 0));
  EXPECT_FALSE(end.Update(false, 4100, 9 * kSecond));
  EXPECT_FALSE(end.Update(true, 4100, 11 * kSecond));
  EXPECT_FALSE(end.Update(true, 4100, 20 * kSecond));
  EXPECT_TRUE(end.Update(true, 4100, 21 * kSecond));
  // The charger has started again, or the external power was removed.
  EXPECT_FALSE(end.Update(false, 4100, 22 * kSecond));
  EXPECT_FALSE(end.Done());
}

TEST(ChargeEnd, DoesNotTakeABatteryThatRestsLowForFull) {
  ChargeEnd end(kFull);
  EXPECT_FALSE(end.Update(true, kFull - 1, 0));
  EXPECT_FALSE(end.Update(true, kFull - 1, 60 * kSecond));
  // The ten seconds begin with the first reading that is high enough.
  EXPECT_FALSE(end.Update(true, kFull, 61 * kSecond));
  EXPECT_TRUE(end.Update(true, kFull, 71 * kSecond));
}

TEST(ChargeEnd, StaysDoneWhileTheVoltageOfTheFullBatterySettles) {
  ChargeEnd end(kFull);
  EXPECT_FALSE(end.Update(true, 4180, 0));
  EXPECT_TRUE(end.Update(true, 4060, 10 * kSecond));
  EXPECT_TRUE(end.Update(true, 4040, 3600 * kSecond));
}

}  // namespace
