#pragma once

#include <cstdint>
#include <expected>
#include <optional>
#include <string_view>

#include "core/clock.h"
#include "core/date_time.h"
#include "core/wall_clock.h"

// The clock of a simulated device (docs/wall-clock.md, On the desktop). It
// starts at the time that the constructor or Set() receives, and counts by the
// desktop's monotonic clock. It forgets the time when the program ends.
//
// It accepts any time from the start of 2000 on. A device's clock rejects a
// time before its firmware's commit (core::EarliestWallTime()), but a test that
// sets a fixed time must still pass after later commits.

namespace bn::hw {

class SimWallClock final : public core::WallClock {
 public:
  // `clock` must outlive this object. Without a `start`, the clock is not set.
  SimWallClock(core::Clock& clock, std::optional<core::DateTime> start) noexcept;

  [[nodiscard]] std::expected<core::DateTime, core::WallClockStatus> Read() noexcept override;
  [[nodiscard]] core::WallClockStatus Set(const core::DateTime& time) noexcept override;
  [[nodiscard]] core::DateTime Earliest() noexcept override;

 private:
  core::Clock& clock_;
  std::optional<core::DateTime> setTo_;
  std::uint64_t setAtUs_ = 0;
};

// Returns the computer's local date and time, or nothing if it is not
// available.
std::optional<core::DateTime> ComputerTime() noexcept;

// Returns the time at which BN_CLOCK=`setting` starts the clock: the time that
// it states, or the computer's time for "now". Returns nothing for any other
// text.
std::optional<core::DateTime> ClockSetting(std::string_view setting) noexcept;

}  // namespace bn::hw
