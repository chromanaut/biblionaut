#include "core/wall_clock.h"

#include <gtest/gtest.h>

#include <chrono>
#include <cstdint>

#include "core/date_time.h"

namespace {

using bn::core::DateTime;
using bn::core::EarliestWallTime;
using bn::core::SecondsSince2000;
using bn::core::WallClockStatus;
using bn::core::WallClockStatusName;

TEST(WallClock, NamesEveryStatus) {
  EXPECT_STREQ(WallClockStatusName(WallClockStatus::kOk), "ok");
  EXPECT_STREQ(WallClockStatusName(WallClockStatus::kNotSet), "not set");
  EXPECT_STREQ(WallClockStatusName(WallClockStatus::kNoAnswer), "no answer");
  EXPECT_STREQ(WallClockStatusName(WallClockStatus::kBadTime), "bad time");
  EXPECT_STREQ(WallClockStatusName(static_cast<WallClockStatus>(200)), "unknown");
}

TEST(WallClock, BelievesNoTimeFromLongBeforeTheBuild) {
  const DateTime earliest = EarliestWallTime();
  EXPECT_TRUE(IsRealTime(earliest));
  EXPECT_GE(earliest, (DateTime{.year = 2026, .month = 1, .day = 1}));
  // The commit came before this run, wherever the computer is, so a clock
  // that is right is never refused.
  const auto now = std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now());
  const std::chrono::sys_seconds start{std::chrono::sys_days{std::chrono::year{2000} / 1 / 1}};
  const std::int64_t furthestBehind = (now - start).count() - 43200;
  EXPECT_LE(std::int64_t{SecondsSince2000(earliest)}, furthestBehind);
}

}  // namespace
