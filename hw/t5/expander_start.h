#pragma once

#include <cstdint>

#include "parts/tps65185.h"
#include "parts/try_again.h"

// The T5's expander (TI's PCA9535) as the board sets it at start
// (t5/board.h). It has no ESP-IDF in it, so the desktop tests run it
// (tests/unit/hw/t5_expander_start_test.cpp).

namespace bn::hw::t5 {

// The expander's registers, each a pair, for port 0 and port 1.
inline constexpr std::uint8_t kExpanderInput0 = 0x00;
inline constexpr std::uint8_t kExpanderOutput0 = 0x02;
inline constexpr std::uint8_t kExpanderPolarity0 = 0x04;
inline constexpr std::uint8_t kExpanderConfig0 = 0x06;
// Port 0: IO0_0 switches on the rail for a radio, which the Lite does not
// have; the rest are not connected. All stay as the expander starts them:
// inputs.
inline constexpr std::uint8_t kPort0Output = 0xFF;
inline constexpr std::uint8_t kPort0Config = 0xFF;
// Port 1: IO1_0 the panel's OE, IO1_1 its MODE, IO1_2 the user key (in),
// IO1_3 the power chip's PWRUP, IO1_4 its VCOM_CTRL, IO1_5 its WAKEUP,
// IO1_6 its PWR_GOOD (in), IO1_7 its INT (in). The outputs are all low,
// which keeps the power chip asleep: it generates no voltage and does not
// answer on I2C.
inline constexpr std::uint8_t kPort1Output = 0x00;
inline constexpr std::uint8_t kPort1Config = 0xC4;

// Sets the expander's outputs to the state they keep while the panel is not
// in use. `write` writes a value to a register and returns whether the
// expander accepted it; `wait` waits a millisecond. It tries each write as
// often as the power chip's driver tries to lower a line. Returns whether
// every write was accepted.
//
// A run that ended during a refresh leaves the power chip awake, so the
// write that puts it to sleep comes first, and nothing that fails afterward
// matters to it. An expander that has just been powered has every output
// latched high and every line an input: port 1's lines become outputs only
// once their levels are known to be low, or the chip would power the panel.
template <typename Write, typename Wait>
bool HoldPanelOff(Write write, Wait wait) noexcept {
  const auto send = [&write, &wait](std::uint8_t reg, std::uint8_t value) {
    return TryAgain(Tps65185::kLowerTries, [&write, reg, value] { return write(reg, value); }, wait);
  };
  const bool low = send(kExpanderOutput0 + 1, kPort1Output);
  const bool driven = low && send(kExpanderConfig0 + 1, kPort1Config);
  const bool polarity0 = send(kExpanderPolarity0, 0x00);
  const bool polarity1 = send(kExpanderPolarity0 + 1, 0x00);
  const bool port0 = send(kExpanderOutput0, kPort0Output) && send(kExpanderConfig0, kPort0Config);
  return driven && polarity0 && polarity1 && port0;
}

}  // namespace bn::hw::t5
