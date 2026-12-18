#include "metalio4plus/vcom_readings.h"

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>

namespace {

using bn::hw::NextVcomStep;
using bn::hw::VcomStep;

TEST(VcomReadings, RequiresAReadingInEachSecondAndWaitsForTheFullTime) {
  EXPECT_EQ(NextVcomStep(99'999, 0, false), VcomStep::kWait);
  for (std::size_t count = 0; count < 45; ++count) {
    const std::uint64_t due = count == 0 ? 100'000 : count * 1'000'000;
    EXPECT_EQ(NextVcomStep(due, count, false), VcomStep::kStart);
    EXPECT_EQ(NextVcomStep(due + 40'000, count, true), VcomStep::kPoll);
    EXPECT_EQ(NextVcomStep(due + 80'000, count + 1, false), VcomStep::kWait);
  }
  EXPECT_EQ(NextVcomStep(45'000'000, 45, false), VcomStep::kComplete);
}

TEST(VcomReadings, RejectsAStalledConversionOrAMissedReading) {
  EXPECT_EQ(NextVcomStep(3'999'999, 3, true), VcomStep::kPoll);
  EXPECT_EQ(NextVcomStep(4'000'000, 3, true), VcomStep::kMissed);
  EXPECT_EQ(NextVcomStep(45'000'000, 3, true), VcomStep::kMissed);
  EXPECT_EQ(NextVcomStep(45'000'000, 44, false), VcomStep::kMissed);
  EXPECT_EQ(NextVcomStep(45'000'000, 44, true), VcomStep::kMissed);
}

}  // namespace
