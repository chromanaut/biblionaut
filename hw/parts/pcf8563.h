#pragma once

#include <cstdint>
#include <expected>

#include "core/date_time.h"
#include "core/wall_clock.h"
#include "parts/register_clock.h"

// NXP's PCF8563 clock, on I2C at 0x51, and Belling's BM8563, which has the
// same registers. The T5, the PaperS3, both Metalio boards and the Eegoread
// A4 and A4 Lite have one or the other.
//
// The chip sets a flag, VL, when its supply falls too low for it to be sure
// of the time, and only a write clears the flag. The flag is set when the
// chip is first powered.
//
// The chip also has an alarm, a timer and an output that repeats its
// crystal, none of which the firmware uses. The output draws more than the
// clock itself: at 3 V the chip draws 250 nA without it and 550 nA with it
// (the datasheet's typical figures), and it is on when the chip is first
// powered. The alarm and the timer pull the chip's interrupt line low, which
// on the PaperS3 reaches the part that switches the board on and off.

namespace bn::hw {

class Pcf8563 final : public RegisterClock {
 public:
  static constexpr std::uint8_t kAddress = 0x51;

  Pcf8563(RegisterPort& port, const core::DateTime& earliest) noexcept : RegisterClock(port, earliest) {}

  // Switches off the output, the timer and both interrupts, where any of
  // them is on. Leaves the time and its flag as they are. Returns false if
  // the chip does not answer.
  [[nodiscard]] bool Start() noexcept;

 protected:
  [[nodiscard]] std::expected<core::DateTime, core::WallClockStatus> Fetch() noexcept override;
  [[nodiscard]] bool Store(const core::DateTime& time) noexcept override;
};

}  // namespace bn::hw
