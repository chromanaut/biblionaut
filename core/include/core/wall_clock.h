#pragma once

#include <cstdint>
#include <expected>

#include "core/date_time.h"

// The device's real-time clock: a chip that keeps the date and the time of day,
// and keeps counting while the device is off, for as long as it has power.
// docs/wall-clock.md describes it. core/clock.h is a different clock, which
// times the firmware's work.
//
// The clock holds the reader's local time, which the reader sets. If nobody has
// set it, or it has lost power since, it counts from an arbitrary time. Read()
// then returns kNotSet, and the screens show no time.
//
// Only one task may use it at a time.

namespace bn::core {

enum class WallClockStatus : std::uint8_t {
  kOk = 0,
  // The clock answers, but its time is not valid.
  kNotSet,
  // The clock does not answer.
  kNoAnswer,
  // Set() rejected a time that is not real, or is before Earliest().
  kBadTime,
};

// Returns "ok", "not set", "no answer", or "bad time".
const char* WallClockStatusName(WallClockStatus status) noexcept;

class WallClock {
 public:
  // Returns the current date and time, or kNotSet or kNoAnswer.
  [[nodiscard]] virtual std::expected<DateTime, WallClockStatus> Read() noexcept = 0;

  // Sets the clock to `time`, and reads it back. Returns kBadTime, and does not
  // change the clock, if Read() would not return that time. Returns kNoAnswer
  // if the clock does not answer, and kNotSet if it answers but did not keep
  // the time.
  [[nodiscard]] virtual WallClockStatus Set(const DateTime& time) noexcept = 0;

  // Returns the earliest time that Read() returns and Set() accepts. A clock
  // that shows an earlier time has lost its setting.
  [[nodiscard]] virtual DateTime Earliest() noexcept = 0;

 protected:
  ~WallClock() = default;  // Never destroyed through the interface.
};

// Returns the earliest time that a clock can correctly show: twelve hours
// before the commit that this firmware was built from, in UTC. No local time is
// more than twelve hours behind UTC. A build outside a Git checkout does not
// know its commit, and uses the start of 2026.
DateTime EarliestWallTime() noexcept;

}  // namespace bn::core
