#pragma once

#include <cstdint>
#include <expected>
#include <optional>
#include <span>

#include "core/date_time.h"
#include "core/wall_clock.h"

// The common part of the clock chips' drivers: the bus to a chip, the BCD
// digits of its time, and the check that a time is valid. The drivers
// (parts/pcf8563.h, parts/ds1307.h) add what differs between the chips. This
// code does not use ESP-IDF, so the tests run it on a desktop.

namespace bn::hw {

// The registers of one chip on a bus. Each call is one transfer, which reads or
// writes consecutive registers from `reg` on. A clock chip does not change its
// time during a transfer, so the digits that one transfer returns belong
// together.
class RegisterPort {
 public:
  // Returns false if the chip does not answer.
  [[nodiscard]] virtual bool Read(std::uint8_t reg, std::span<std::uint8_t> out) noexcept = 0;
  [[nodiscard]] virtual bool Write(std::uint8_t reg, std::span<const std::uint8_t> bytes) noexcept = 0;

 protected:
  ~RegisterPort() = default;  // Never destroyed through the interface.
};

// Returns `value`, at most 99, in BCD, the format of every number in the chips:
// two decimal digits of four bits each.
constexpr std::uint8_t ToBcd(unsigned value) noexcept {
  return static_cast<std::uint8_t>(((value / 10U) << 4U) | (value % 10U));
}

// Returns `reg` without the bits that are not part of its number. The chips may
// return anything in their unused bits, and the chips of both Metalio boards
// do.
constexpr std::uint8_t Masked(std::uint8_t reg, unsigned mask) noexcept {
  return static_cast<std::uint8_t>(unsigned{reg} & mask);
}

// The time in a chip's registers, without the bits that are not part of a
// number.
struct ClockDigits {
  std::uint8_t second = 0;
  std::uint8_t minute = 0;
  std::uint8_t hour = 0;
  std::uint8_t day = 0;
  std::uint8_t month = 0;
  std::uint8_t year = 0;  // The last two digits of 2000 to 2099.
};

// Returns the time that `digits` hold, or nothing if one of them is not a
// decimal digit or if no such time exists.
std::optional<core::DateTime> TimeOfDigits(const ClockDigits& digits) noexcept;

// Implements the application's clock with a clock chip.
class RegisterClock : public core::WallClock {
 public:
  [[nodiscard]] std::expected<core::DateTime, core::WallClockStatus> Read() noexcept final;
  [[nodiscard]] core::WallClockStatus Set(const core::DateTime& time) noexcept final;
  [[nodiscard]] core::DateTime Earliest() noexcept final { return earliest_; }

 protected:
  // `port` must outlive this object. The clock treats a time before `earliest`
  // as not set.
  RegisterClock(RegisterPort& port, const core::DateTime& earliest) noexcept : port_(port), earliest_(earliest) {}
  ~RegisterClock() = default;

  RegisterPort& Port() noexcept { return port_; }

  // Returns the time in the chip's registers, kNotSet if the chip's flags
  // report that the time is wrong, or kNoAnswer.
  [[nodiscard]] virtual std::expected<core::DateTime, core::WallClockStatus> Fetch() noexcept = 0;
  // Writes `time`, which is valid, to the chip, and clears the flags that
  // report a wrong time. Returns false if the chip does not answer.
  [[nodiscard]] virtual bool Store(const core::DateTime& time) noexcept = 0;

 private:
  RegisterPort& port_;
  core::DateTime earliest_;
};

}  // namespace bn::hw
