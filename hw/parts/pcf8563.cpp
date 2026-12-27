#include "parts/pcf8563.h"

#include <array>
#include <cstdint>
#include <expected>

#include "core/date_time.h"
#include "core/wall_clock.h"
#include "parts/register_clock.h"

// The registers and their bits are from NXP's PCF8563 datasheet (Rev. 10,
// section 8), and Belling's BM8563 datasheet (V1.1) gives the same ones.

namespace bn::hw {

namespace {

constexpr std::uint8_t kControl1 = 0x00;
constexpr unsigned kTestClock = 0x80U;  // TEST1: counts an external clock.
constexpr unsigned kStopped = 0x20U;    // STOP: the clock does not count.
constexpr std::uint8_t kControl2 = 0x01;
constexpr unsigned kInterrupts = 0x03U;  // AIE and TIE: the alarm's and the timer's.
// The time is in registers 0x02 to 0x08: seconds, minutes, hours, day,
// weekday, month and year.
constexpr unsigned kLowVoltage = 0x80U;  // VL, above the seconds.
constexpr std::uint8_t kOutput = 0x0D;
constexpr unsigned kOutputOn = 0x80U;  // FE.
constexpr std::uint8_t kTimer = 0x0E;
constexpr unsigned kTimerOn = 0x80U;  // TE.
// The timer's slowest source, which the datasheet asks for while the timer
// is off, to save power.
constexpr std::uint8_t kTimerOff = 0x03;

}  // namespace

bool Pcf8563::Start() noexcept {
  // Writes only what is not already so: a write to a register is a chance to
  // disturb it, and this runs at every start.
  const auto clear = [this](std::uint8_t reg, unsigned bits, std::uint8_t to) noexcept {
    std::array<std::uint8_t, 1> value{};
    if (!Port().Read(reg, value)) {
      return false;
    }
    const std::array<std::uint8_t, 1> cleared = {to};
    return (unsigned{value[0]} & bits) == 0 || Port().Write(reg, cleared);
  };
  // The interrupts first: they are what can reach the rest of a board.
  const bool interrupts = clear(kControl2, kInterrupts, 0);
  const bool timer = clear(kTimer, kTimerOn, kTimerOff);
  const bool output = clear(kOutput, kOutputOn, 0);
  return interrupts && timer && output;
}

std::expected<core::DateTime, core::WallClockStatus> Pcf8563::Fetch() noexcept {
  // Both control registers and the time.
  std::array<std::uint8_t, 9> regs{};
  if (!Port().Read(kControl1, regs)) {
    return std::unexpected(core::WallClockStatus::kNoAnswer);
  }
  if ((unsigned{regs[0]} & (kTestClock | kStopped)) != 0 || (unsigned{regs[2]} & kLowVoltage) != 0) {
    return std::unexpected(core::WallClockStatus::kNotSet);
  }
  // The month's top bit counts centuries, and every year here is in the
  // same one.
  const auto time = TimeOfDigits({.second = Masked(regs[2], 0x7FU),
                                  .minute = Masked(regs[3], 0x7FU),
                                  .hour = Masked(regs[4], 0x3FU),
                                  .day = Masked(regs[5], 0x3FU),
                                  .month = Masked(regs[7], 0x1FU),
                                  .year = regs[8]});
  if (!time) {
    return std::unexpected(core::WallClockStatus::kNotSet);
  }
  return *time;
}

bool Pcf8563::Store(const core::DateTime& time) noexcept {
  // Both control registers at zero, which lets the clock count and keeps its
  // interrupts off, and then the time, in one transfer: the datasheet warns
  // that a time written in parts can change between them. The seconds' top
  // bit is VL, which this clears.
  const std::array<std::uint8_t, 9> regs = {0,
                                            0,
                                            ToBcd(time.second),
                                            ToBcd(time.minute),
                                            ToBcd(time.hour),
                                            ToBcd(time.day),
                                            core::WeekdayOf(time),
                                            ToBcd(time.month),
                                            ToBcd(unsigned{time.year} - core::kFirstYear)};
  return Port().Write(kControl1, regs);
}

}  // namespace bn::hw
