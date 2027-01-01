#include "parts/ds1307.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>

#include "core/date_time.h"
#include "core/wall_clock.h"
#include "parts/register_clock.h"

// The registers and their bits are from the datasheets of the DS1307, the
// DS3231 (figure 1), the M41T00S (table 2), and the BQ32002 (section 7.6).

namespace bn::hw {

namespace {

// The time is in registers 0x00 to 0x06: seconds, minutes, hours, weekday (1 to
// 7), day, month, and year.
constexpr std::uint8_t kSeconds = 0x00;
constexpr std::size_t kTimeBytes = 7;
constexpr unsigned kStopped = 0x80U;        // CH, ST, or STOP, above the seconds; 0 on a DS3231.
constexpr unsigned kCrystalFailed = 0x80U;  // OF, above the minutes; 0 on a DS1307 and a DS3231.
// Above the hours, the DS1307 and the DS3231 have a bit that selects 12-hour
// mode. The firmware never sets it.
constexpr unsigned kTwelveHours = 0x40U;

// The DS3231's control and status registers.
constexpr std::uint8_t kDs3231Control = 0x0E;
// INTCN alone: the crystal runs on battery power, and the chip sends no
// interrupts and no square wave.
constexpr std::uint8_t kDs3231Quiet = 0x04;
constexpr std::size_t kDs3231Status = 0x0F;
constexpr unsigned kDs3231Failed = 0x80U;  // OSF.

// The number of registers that a chip has.
constexpr std::size_t kDs3231Registers = 19;
constexpr std::size_t kM41t00sRegisters = 8;
// The most registers after which Identify() looks for a repeat. A longer repeat
// would leave too few registers to compare.
constexpr std::size_t kMostRegisters = 20;

// Returns whether `regs` repeat after `count` registers.
bool StartsAgainAfter(std::span<const std::uint8_t, Ds1307::kLookBytes> regs, std::size_t count) noexcept {
  return std::ranges::equal(regs.subspan(count), regs.first(regs.size() - count));
}

}  // namespace

const char* Ds1307::ChipName(Chip chip) noexcept {
  switch (chip) {
    case Chip::kUnknown:
      break;
    case Chip::kDs1307:
      return "like a DS1307";
    case Chip::kDs3231:
      return "a DS3231";
  }
  return "unknown";
}

Ds1307::Chip Ds1307::Identify(std::span<const std::uint8_t, kLookBytes> regs) noexcept {
  for (std::size_t count = kM41t00sRegisters; count <= kMostRegisters; ++count) {
    if (StartsAgainAfter(regs, count)) {
      if (count == kDs3231Registers) {
        return Chip::kDs3231;
      }
      return count == kM41t00sRegisters ? Chip::kDs1307 : Chip::kUnknown;
    }
  }
  // The DS1307 has 64 registers, and the BQ32002 has some at 0x20.
  return Chip::kDs1307;
}

bool Ds1307::Start() noexcept {
  std::array<std::uint8_t, kLookBytes> first{};
  std::array<std::uint8_t, kLookBytes> second{};
  if (!Port().Read(kSeconds, first) || !Port().Read(kSeconds, second)) {
    return false;
  }
  // A transfer that passes the chip's last register can return two different
  // times, because the clock may advance within it. The registers then seem not
  // to repeat, like a DS1307's. The clock advances once a second, so this
  // cannot happen in both transfers.
  const Chip once = Identify(first);
  chip_ = once == Chip::kDs1307 ? Identify(second) : once;
  return chip_ != Chip::kUnknown;
}

std::expected<core::DateTime, core::WallClockStatus> Ds1307::Fetch() noexcept {
  if (chip_ == Chip::kUnknown) {
    return std::unexpected(core::WallClockStatus::kNoAnswer);
  }
  std::array<std::uint8_t, kDs3231Status + 1> regs{};
  const bool flagged = chip_ == Chip::kDs3231;
  if (!Port().Read(kSeconds, std::span(regs).first(flagged ? regs.size() : kTimeBytes))) {
    return std::unexpected(core::WallClockStatus::kNoAnswer);
  }
  if ((unsigned{regs[0]} & kStopped) != 0 || (unsigned{regs[1]} & kCrystalFailed) != 0 ||
      (unsigned{regs[2]} & kTwelveHours) != 0 || (flagged && (unsigned{regs[kDs3231Status]} & kDs3231Failed) != 0)) {
    return std::unexpected(core::WallClockStatus::kNotSet);
  }
  const auto time = TimeOfDigits({.second = Masked(regs[0], 0x7FU),
                                  .minute = Masked(regs[1], 0x7FU),
                                  .hour = Masked(regs[2], 0x3FU),
                                  .day = Masked(regs[4], 0x3FU),
                                  .month = Masked(regs[5], 0x1FU),
                                  .year = regs[6]});
  if (!time) {
    return std::unexpected(core::WallClockStatus::kNotSet);
  }
  return *time;
}

bool Ds1307::Store(const core::DateTime& time) noexcept {
  if (chip_ == Chip::kUnknown) {
    return false;
  }
  // The top bits, which are 0, start the clock, clear the flag above the
  // minutes, and select 24-hour mode.
  const std::array<std::uint8_t, kTimeBytes> regs = {ToBcd(time.second),
                                                     ToBcd(time.minute),
                                                     ToBcd(time.hour),
                                                     static_cast<std::uint8_t>(core::WeekdayOf(time) + 1),
                                                     ToBcd(time.day),
                                                     ToBcd(time.month),
                                                     ToBcd(unsigned{time.year} - core::kFirstYear)};
  if (!Port().Write(kSeconds, regs)) {
    return false;
  }
  if (chip_ != Chip::kDs3231) {
    return true;
  }
  // The control register, and then the status register. The 0 in the status
  // register clears OSF and switches off the 32 kHz output.
  const std::array<std::uint8_t, 2> flags = {kDs3231Quiet, 0};
  return Port().Write(kDs3231Control, flags);
}

}  // namespace bn::hw
