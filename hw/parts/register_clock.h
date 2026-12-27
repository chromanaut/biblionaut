#pragma once

#include <cstdint>
#include <expected>
#include <optional>
#include <span>

#include "core/date_time.h"
#include "core/wall_clock.h"

// What the drivers of the clock chips share: the bus they reach a chip
// through, the digits a chip keeps, and the rules for a time worth showing.
// The drivers (parts/pcf8563.h, parts/ds1307.h) add what each chip does its
// own way. None of this uses ESP-IDF, so tests run it on a desktop.

namespace bn::hw {

// The registers of one chip on a bus. Each call is one transfer, which reads
// or writes consecutive registers from `reg` on. The clock chips hold their
// time still during a transfer, so its digits belong together.
class RegisterPort {
 public:
  // Returns false if the chip does not answer.
  [[nodiscard]] virtual bool Read(std::uint8_t reg, std::span<std::uint8_t> out) noexcept = 0;
  [[nodiscard]] virtual bool Write(std::uint8_t reg, std::span<const std::uint8_t> bytes) noexcept = 0;

 protected:
  ~RegisterPort() = default;  // Never destroyed through the interface.
};

// `value`, at most 99, as two decimal digits of four bits each, as the chips
// keep every number (BCD).
constexpr std::uint8_t ToBcd(unsigned value) noexcept {
  return static_cast<std::uint8_t>(((value / 10U) << 4U) | (value % 10U));
}

// `reg` without the bits that are not part of its number. A chip may return
// anything in the bits it does not use, and both Metalio boards' chips do.
constexpr std::uint8_t Masked(std::uint8_t reg, unsigned mask) noexcept {
  return static_cast<std::uint8_t>(unsigned{reg} & mask);
}

// The time in a chip's registers, each without the bits that are not
// part of its number.
struct ClockDigits {
  std::uint8_t second = 0;
  std::uint8_t minute = 0;
  std::uint8_t hour = 0;
  std::uint8_t day = 0;
  std::uint8_t month = 0;
  std::uint8_t year = 0;  // The last two digits of 2000 to 2099.
};

// The time that `digits` hold, or nothing if one of them is not a decimal
// digit or the time is not real.
std::optional<core::DateTime> TimeOfDigits(const ClockDigits& digits) noexcept;

// A clock chip as the application's clock.
class RegisterClock : public core::WallClock {
 public:
  [[nodiscard]] std::expected<core::DateTime, core::WallClockStatus> Read() noexcept final;
  [[nodiscard]] core::WallClockStatus Set(const core::DateTime& time) noexcept final;
  [[nodiscard]] core::DateTime Earliest() noexcept final { return earliest_; }

 protected:
  // `port` must outlive the clock. The clock counts a time before `earliest`
  // as not set.
  RegisterClock(RegisterPort& port, const core::DateTime& earliest) noexcept : port_(port), earliest_(earliest) {}
  ~RegisterClock() = default;

  RegisterPort& Port() noexcept { return port_; }

  // The time that the chip's registers hold, or kNotSet if its flags say
  // that the time is wrong, or kNoAnswer.
  [[nodiscard]] virtual std::expected<core::DateTime, core::WallClockStatus> Fetch() noexcept = 0;
  // Writes a real time to the chip, and clears the flags that say the time
  // is wrong. Returns false if the chip does not answer.
  [[nodiscard]] virtual bool Store(const core::DateTime& time) noexcept = 0;

 private:
  RegisterPort& port_;
  core::DateTime earliest_;
};

}  // namespace bn::hw
