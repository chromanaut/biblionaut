#pragma once

#include <cstdint>
#include <expected>

#include "core/date_time.h"
#include "core/wall_clock.h"
#include "parts/register_clock.h"

// NXP's PCF8563 clock, on I2C at 0x51, and Belling's BM8563, which has the same
// registers. The T5, the PaperS3, both Metalio boards, and the Eegoread A4 and
// A4 Lite have one or the other (docs/wall-clock.md).
//
// The chip sets a flag, VL, when its supply voltage falls too low to guarantee
// the time, and when it first gets power. Only a write clears the flag.
//
// The chip also has an alarm, a timer, and an output for its crystal's clock
// signal. The firmware uses none of them, and Start() switches them off. The
// output is on when the chip first gets power, and more than doubles what the
// chip draws: at 3 V, typically 550 nA with it and 250 nA without (datasheet).
// The alarm and the timer pull the chip's interrupt line low, which on the
// PaperS3 reaches the part that switches the board on and off.

namespace bn::hw {

class Pcf8563 final : public RegisterClock {
 public:
  static constexpr std::uint8_t kAddress = 0x51;

  Pcf8563(RegisterPort& port, const core::DateTime& earliest) noexcept : RegisterClock(port, earliest) {}

  // Switches off the output, the timer, and both interrupts, if any of them is
  // on. Does not change the time or the VL flag. Returns false if the chip does
  // not answer.
  [[nodiscard]] bool Start() noexcept;

 protected:
  [[nodiscard]] std::expected<core::DateTime, core::WallClockStatus> Fetch() noexcept override;
  [[nodiscard]] bool Store(const core::DateTime& time) noexcept override;
};

}  // namespace bn::hw
