#include "core/wall_clock.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <expected>
#include <optional>
#include <string_view>

#include "core/clock.h"
#include "core/date_time.h"
#include "desktop/device_profile.h"
#include "desktop/sim_wall_clock.h"
#include "hw/platform.h"

namespace bn::hw {

namespace {

constexpr core::DateTime kEarliest = {.year = core::kFirstYear, .month = 1, .day = 1};

// Returns the time at which the environment variable BN_CLOCK starts the clock.
std::optional<core::DateTime> StartFromEnvironment() noexcept {
  // NOLINTNEXTLINE(concurrency-mt-unsafe): read once; nothing sets the environment as the loop runs.
  const char* const setting = std::getenv("BN_CLOCK");
  if (setting == nullptr) {
    return std::nullopt;
  }
  const std::optional<core::DateTime> start = ClockSetting(setting);
  if (!start) {
    std::fprintf(stderr,
                 "BN_CLOCK=%s is not a time such as \"2026-12-24 13:45:10\", nor \"now\": the clock is not set.\n",
                 setting);
  }
  return start;
}

}  // namespace

SimWallClock::SimWallClock(core::Clock& clock, std::optional<core::DateTime> start) noexcept
    : clock_(clock), setTo_(start), setAtUs_(clock.NowUs()) {}

std::expected<core::DateTime, core::WallClockStatus> SimWallClock::Read() noexcept {
  if (!setTo_) {
    return std::unexpected(core::WallClockStatus::kNotSet);
  }
  const std::uint64_t since = (clock_.NowUs() - setAtUs_) / 1'000'000;
  const std::uint64_t seconds = core::SecondsSince2000(*setTo_) + since;
  return core::TimeAfter2000(static_cast<std::uint32_t>(std::min<std::uint64_t>(seconds, UINT32_MAX)));
}

core::WallClockStatus SimWallClock::Set(const core::DateTime& time) noexcept {
  if (!core::IsRealTime(time)) {
    return core::WallClockStatus::kBadTime;
  }
  setTo_ = time;
  setAtUs_ = clock_.NowUs();
  return core::WallClockStatus::kOk;
}

core::DateTime SimWallClock::Earliest() noexcept { return kEarliest; }

std::optional<core::DateTime> ComputerTime() noexcept {
  const std::time_t now = std::time(nullptr);
  // NOLINTNEXTLINE(concurrency-mt-unsafe): only the main thread requests local time.
  const std::tm* const local = std::localtime(&now);
  if (local == nullptr) {
    return std::nullopt;
  }
  // The C library may report a leap second as 60. Count it as second 59.
  const core::DateTime time = {.year = static_cast<std::uint16_t>(local->tm_year + 1900),
                               .month = static_cast<std::uint8_t>(local->tm_mon + 1),
                               .day = static_cast<std::uint8_t>(local->tm_mday),
                               .hour = static_cast<std::uint8_t>(local->tm_hour),
                               .minute = static_cast<std::uint8_t>(local->tm_min),
                               .second = static_cast<std::uint8_t>(std::min(local->tm_sec, 59))};
  return core::IsRealTime(time) ? std::optional(time) : std::nullopt;
}

std::optional<core::DateTime> ClockSetting(std::string_view setting) noexcept {
  return setting == "now" ? ComputerTime() : core::ParseTime(setting);
}

core::WallClock* SystemWallClock() noexcept {
  if (!ChosenDevice().wallClock) {
    return nullptr;
  }
  static SimWallClock instance(SystemClock(), StartFromEnvironment());
  return &instance;
}

}  // namespace bn::hw
