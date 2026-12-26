#pragma once

#include <cstdint>

#include "parts/try_again.h"

// The lines of the Metalio E-Ink 4 Plus's expander that must be low while
// nothing drives the panel, and how the board lowers them at start and before
// it sleeps (metalio4plus/board.h). It has no ESP-IDF in it, so the desktop
// tests run it (tests/unit/hw/metalio4plus_panel_lines_test.cpp).

namespace bn::hw {

// The TPS65185's lines on the expander's port 0, as bits of the port.
inline constexpr unsigned kTpsVcomControl = 0x01U;  // P00.
inline constexpr unsigned kTpsPowerUp = 0x02U;      // P01.
inline constexpr unsigned kTpsWakeUp = 0x04U;       // P02.
inline constexpr unsigned kTpsLines = kTpsVcomControl | kTpsPowerUp | kTpsWakeUp;

// The vibration motor's line on the expander's port 0, high while the motor
// runs, as the maker's firmware drives it.
inline constexpr unsigned kMotor = 0x08U;  // P03.

namespace metalio4plus {

// How many times the board tries to lower the TPS65185's lines, at start and
// each time it parks for sleep.
inline constexpr int kLowerTries = 5;

// Lowers the TPS65185's three lines. `lower` lowers the lines it is given on
// port 0 and returns whether the expander accepted the change; `wait` waits
// about a millisecond. Returns whether they are low.
template <typename Lower, typename Wait>
bool LowerPanelLines(Lower lower, Wait wait) noexcept {
  return TryAgain(kLowerTries, [&lower] { return lower(kTpsLines); }, wait);
}

// Puts the TPS65185 to sleep at start, and switches the motor off. If the
// chip may be `awake`, it lowers VCOM_CTRL and PWRUP, calls `beforeSleep`,
// which gives the rails their time to fall, and then lowers WAKEUP, as the
// maker's firmware does. The second change lowers every line again, in case
// the first was lost. Returns whether every line is low.
template <typename Lower, typename Wait, typename BeforeSleep>
bool HoldPanelOff(bool awake, Lower lower, Wait wait, BeforeSleep beforeSleep) noexcept {
  (void)TryAgain(kLowerTries, [&lower] { return lower(kTpsVcomControl | kTpsPowerUp | kMotor); }, wait);
  if (awake) {
    beforeSleep();
  }
  return TryAgain(kLowerTries, [&lower] { return lower(kTpsLines | kMotor); }, wait);
}

// What the board writes back to port 0's outputs and configuration as it
// leaves its sleep, given what it found there: neither the TPS65185 nor the
// motor starts again, whatever either was doing.
constexpr std::uint8_t OutputsAfterSleep(std::uint8_t found) noexcept {
  return static_cast<std::uint8_t>(unsigned{found} & ~(kTpsLines | kMotor));
}
// The expander pulls a line that is an input up, so the TPS65185's lines
// stay outputs.
constexpr std::uint8_t ConfigurationAfterSleep(std::uint8_t found) noexcept {
  return static_cast<std::uint8_t>(unsigned{found} & ~kTpsLines);
}

}  // namespace metalio4plus

}  // namespace bn::hw
