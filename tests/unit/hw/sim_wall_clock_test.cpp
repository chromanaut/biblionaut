#include "desktop/sim_wall_clock.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <expected>
#include <optional>

#include "core/clock.h"
#include "core/date_time.h"
#include "core/wall_clock.h"
#include "desktop/device_profile.h"
#include "hw/platform.h"

namespace {

using bn::core::DateTime;
using bn::core::WallClockStatus;
using bn::hw::ClockSetting;
using bn::hw::SimWallClock;
using Time = std::expected<DateTime, WallClockStatus>;

constexpr DateTime kNewYearsEve = {.year = 2026, .month = 12, .day = 31, .hour = 23, .minute = 59, .second = 58};

class HeldClock final : public bn::core::Clock {
 public:
  std::uint64_t NowUs() noexcept override { return nowUs; }
  std::uint64_t nowUs = 5'000'000;
};

TEST(SimWallClock, IsNotSetUntilItIsGivenATime) {
  HeldClock clock;
  SimWallClock wall(clock, std::nullopt);
  EXPECT_EQ(wall.Read(), Time(std::unexpect, WallClockStatus::kNotSet));
  EXPECT_EQ(wall.Set(kNewYearsEve), WallClockStatus::kOk);
  EXPECT_EQ(wall.Read(), Time(kNewYearsEve));
}

TEST(SimWallClock, CountsOnFromItsTime) {
  HeldClock clock;
  SimWallClock wall(clock, kNewYearsEve);
  clock.nowUs += 1'999'999;
  EXPECT_EQ(wall.Read(), Time(DateTime{.year = 2026, .month = 12, .day = 31, .hour = 23, .minute = 59, .second = 59}));
  clock.nowUs += 1;
  EXPECT_EQ(wall.Read(), Time(DateTime{.year = 2027, .month = 1, .day = 1}));
}

TEST(SimWallClock, KeepsItsTimeWhenItIsGivenABadOne) {
  HeldClock clock;
  SimWallClock wall(clock, kNewYearsEve);
  EXPECT_EQ(wall.Set({.year = 2026, .month = 2, .day = 30}), WallClockStatus::kBadTime);
  EXPECT_EQ(wall.Read(), Time(kNewYearsEve));
  EXPECT_EQ(wall.Set(wall.Earliest()), WallClockStatus::kOk);
}

TEST(SimWallClock, TakesItsFirstTimeFromTheSetting) {
  EXPECT_EQ(ClockSetting("2026-12-31 23:59:58"), std::optional(kNewYearsEve));
  EXPECT_EQ(ClockSetting("2026-12-31"), std::nullopt);
  EXPECT_EQ(ClockSetting(""), std::nullopt);
  // "now" gives the computer's own time, which advances by at most a second
  // between the two calls.
  const std::optional<DateTime> before = bn::hw::ComputerTime();
  const std::optional<DateTime> now = ClockSetting("now");
  if (!before || !now) {
    FAIL() << "the computer has no time";
  }
  EXPECT_LE(SecondsSince2000(*now) - SecondsSince2000(*before), 1u);
}

TEST(SimWallClock, IsOnEveryDeviceButTheX4) {
  for (const bn::hw::DeviceProfile& device : bn::hw::Devices()) {
    EXPECT_EQ(device.wallClock, &device != &bn::hw::X4()) << device.name;
  }
  // By default, the desktop simulates an X4.
  EXPECT_EQ(bn::hw::SystemWallClock(), nullptr);
}

}  // namespace
