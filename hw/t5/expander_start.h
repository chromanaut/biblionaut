#pragma once

#include <cstdint>

#include "parts/tps65185.h"
#include "parts/try_again.h"

// Sets up the T5's expander, a PCA9535, at start (docs/t5.md, Detecting the
// board). This header uses no ESP-IDF, so desktop tests can run it
// (tests/unit/hw/t5_expander_start_test.cpp).

namespace bn::hw::t5 {

// The expander's registers for port 0. Each register for port 1 is the next
// address.
inline constexpr std::uint8_t kExpanderInput0 = 0x00;
inline constexpr std::uint8_t kExpanderOutput0 = 0x02;
inline constexpr std::uint8_t kExpanderPolarity0 = 0x04;
inline constexpr std::uint8_t kExpanderConfig0 = 0x06;
// Port 0 stays in its power-on state, with every pin an input. IO0_0 switches
// the power rail of a radio that the Lite does not have, and the other pins are
// not connected.
inline constexpr std::uint8_t kPort0Output = 0xFF;
inline constexpr std::uint8_t kPort0Config = 0xFF;
// Port 1 has the panel's outputs (kT5PanelOutputs, t5/board.h), and three
// inputs: the user key (IO1_2), and the power chip's PWR_GOOD (IO1_6) and INT
// (IO1_7). Low outputs keep the power chip asleep, so that it generates no
// voltage.
inline constexpr std::uint8_t kPort1Output = 0x00;
inline constexpr std::uint8_t kPort1Config = 0xC4;

// Switches off the panel's power, and returns whether the expander accepted
// every write. `write(reg, value)` writes a register and returns whether the
// expander accepted it. `wait` waits a millisecond. The function tries each
// write up to Tps65185::kLowerTries times.
//
// The write that lowers port 1's outputs comes first, because a run that ended
// during a refresh leaves the power chip awake. It must also succeed before the
// pins become outputs: at power-on, the expander latches every output high, and
// those levels would make the power chip power the panel.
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
