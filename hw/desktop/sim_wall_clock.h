#pragma once

#include <cstdint>
#include <expected>
#include <optional>
#include <string_view>

#include "core/clock.h"
#include "core/date_time.h"
#include "core/wall_clock.h"

// The clock of a simulated device that has one (hw/desktop/device_profile.h).
// It counts from the time it starts at or is set to, by the desktop's
// monotonic clock, and forgets the time when the program ends.
//
// The clock takes any time from the start of 2000 on. A device's clock takes
// none from before its firmware's commit (core::EarliestWallTime()), but a
// test that sets a fixed time must go on passing after later commits.

namespace bn::hw {

class SimWallClock final : public core::WallClock {
 public:
  // `clock` must outlive this. Without a `start`, the clock is not set.
  SimWallClock(core::Clock& clock, std::optional<core::DateTime> start) noexcept;

  [[nodiscard]] std::expected<core::DateTime, core::WallClockStatus> Read() noexcept override;
  [[nodiscard]] core::WallClockStatus Set(const core::DateTime& time) noexcept override;
  [[nodiscard]] core::DateTime Earliest() noexcept override;

 private:
  core::Clock& clock_;
  std::optional<core::DateTime> setTo_;
  std::uint64_t setAtUs_ = 0;
};

// The computer's own date and time.
std::optional<core::DateTime> ComputerTime() noexcept;

// The time that BN_CLOCK=`setting` starts the clock at: the time it states,
// or the computer's for "now". Nothing if it is neither.
std::optional<core::DateTime> ClockSetting(std::string_view setting) noexcept;

}  // namespace bn::hw
