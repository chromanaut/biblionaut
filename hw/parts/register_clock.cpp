#include "parts/register_clock.h"

#include <cstdint>
#include <expected>
#include <optional>

#include "core/date_time.h"
#include "core/wall_clock.h"

namespace bn::hw {

namespace {

// FromBcd() returns kNotDigits if either digit is not decimal. No field of a
// time can hold that number, so core::IsRealTime() rejects it.
constexpr unsigned kNotDigits = 255;
constexpr unsigned FromBcd(std::uint8_t digits) noexcept {
  const unsigned tens = unsigned{digits} >> 4U;
  const unsigned ones = unsigned{digits} & 0x0FU;
  return tens <= 9 && ones <= 9 ? (tens * 10U) + ones : kNotDigits;
}

}  // namespace

std::optional<core::DateTime> TimeOfDigits(const ClockDigits& digits) noexcept {
  const core::DateTime time = {.year = static_cast<std::uint16_t>(core::kFirstYear + FromBcd(digits.year)),
                               .month = static_cast<std::uint8_t>(FromBcd(digits.month)),
                               .day = static_cast<std::uint8_t>(FromBcd(digits.day)),
                               .hour = static_cast<std::uint8_t>(FromBcd(digits.hour)),
                               .minute = static_cast<std::uint8_t>(FromBcd(digits.minute)),
                               .second = static_cast<std::uint8_t>(FromBcd(digits.second))};
  return core::IsRealTime(time) ? std::optional(time) : std::nullopt;
}

std::expected<core::DateTime, core::WallClockStatus> RegisterClock::Read() noexcept {
  const std::expected<core::DateTime, core::WallClockStatus> time = Fetch();
  // A chip can lose its time without setting its flag, so the date must also be
  // one on which this firmware can be running.
  if (time && *time < earliest_) {
    return std::unexpected(core::WallClockStatus::kNotSet);
  }
  return time;
}

core::WallClockStatus RegisterClock::Set(const core::DateTime& time) noexcept {
  if (!core::IsRealTime(time) || time < earliest_) {
    return core::WallClockStatus::kBadTime;
  }
  if (!Store(time)) {
    return core::WallClockStatus::kNoAnswer;
  }
  const std::expected<core::DateTime, core::WallClockStatus> kept = Read();
  if (!kept) {
    return kept.error();
  }
  // The chip may have counted a second since the write. If it returns an
  // earlier time, this difference wraps to a large number.
  const std::uint32_t since = core::SecondsSince2000(*kept) - core::SecondsSince2000(time);
  return since <= 1 ? core::WallClockStatus::kOk : core::WallClockStatus::kNotSet;
}

}  // namespace bn::hw
