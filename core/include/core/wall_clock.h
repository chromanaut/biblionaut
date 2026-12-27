#pragma once

#include <cstdint>
#include <expected>

#include "core/date_time.h"

// The device's real-time clock: a chip with a crystal of its own that keeps
// the date and the time of day, and goes on counting while the device is off
// for as long as something powers it (docs/wall-clock.md).
//
// The clock keeps the reader's local time, and nothing on the device knows
// the right time: the reader sets it. A clock that nobody has set, or that
// has lost its power since, still counts from some meaningless time. Read()
// reports such a clock as not set, and a screen then shows no time at all.
//
// This is not the clock that times the firmware's work (core/clock.h), which
// starts from zero at every start and never jumps.
//
// One task uses it at a time.

namespace bn::core {

enum class WallClockStatus : std::uint8_t {
  kOk = 0,
  // The clock answers, but the time it keeps means nothing.
  kNotSet,
  // The clock does not answer.
  kNoAnswer,
  // Set() was given a time that is not real, or is before Earliest().
  kBadTime,
};

// "ok", "not set", "no answer" or "bad time".
const char* WallClockStatusName(WallClockStatus status) noexcept;

class WallClock {
 public:
  // The date and time now, or kNotSet or kNoAnswer.
  [[nodiscard]] virtual std::expected<DateTime, WallClockStatus> Read() noexcept = 0;

  // Sets the clock, which counts on from `time`, and reads it back. Returns
  // kBadTime, and leaves the clock as it was, for a time that Read() would
  // not return. Returns kNoAnswer if the clock does not answer, and kNotSet
  // if it answers but did not keep the time.
  [[nodiscard]] virtual WallClockStatus Set(const DateTime& time) noexcept = 0;

  // The earliest time that Read() returns and Set() accepts. A clock that
  // reads earlier has lost the time.
  [[nodiscard]] virtual DateTime Earliest() noexcept = 0;

 protected:
  ~WallClock() = default;  // Never destroyed through the interface.
};

// The earliest time that a device's clock can show: twelve hours before the
// commit that this firmware was built from, in UTC. No place's local time is
// more than twelve hours behind UTC, so a clock that is right never reads
// earlier than this. A build made outside a Git checkout knows no commit, and
// uses the start of 2026.
DateTime EarliestWallTime() noexcept;

}  // namespace bn::core
