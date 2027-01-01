#pragma once

#include <cstdint>

#include "parts/tps65185.h"
#include "parts/try_again.h"

// The lines of the expander that must be low while nothing drives the panel,
// and how the board lowers them at start and before it sleeps
// (metalio4plus/board.h). Uses no ESP-IDF, so desktop tests run it
// (tests/unit/hw/metalio4plus_panel_lines_test.cpp).

namespace bn::hw {

// The TPS65185's lines on the expander's port 0, as bits of the port.
inline constexpr unsigned kTpsVcomControl = 0x01U;  // P00.
inline constexpr unsigned kTpsPowerUp = 0x02U;      // P01.
inline constexpr unsigned kTpsWakeUp = 0x04U;       // P02.
inline constexpr unsigned kTpsLines = kTpsVcomControl | kTpsPowerUp | kTpsWakeUp;

// The vibration motor's line on port 0. The motor runs while it is high.
inline constexpr unsigned kMotor = 0x08U;  // P03.

namespace metalio4plus {

// Lowers the TPS65185's three lines, in up to Tps65185::kLowerTries tries.
// `lower` lowers the lines that it receives on port 0, and returns whether the
// expander accepted the change. `wait` runs between two tries. Returns whether
// the expander accepted the change in any try.
template <typename Lower, typename Wait>
bool LowerPanelLines(Lower lower, Wait wait) noexcept {
  return TryAgain(Tps65185::kLowerTries, [&lower] { return lower(kTpsLines); }, wait);
}

// Puts the TPS65185 to sleep at start, and switches the motor off. Lowers
// VCOM_CTRL and PWRUP. If the chip may be `awake`, calls `beforeSleep`, which
// waits while the rails fall. Then lowers WAKEUP, and the other lines again in
// case the first change was lost. Returns whether the expander accepted the
// second change.
template <typename Lower, typename Wait, typename BeforeSleep>
bool HoldPanelOff(bool awake, Lower lower, Wait wait, BeforeSleep beforeSleep) noexcept {
  (void)TryAgain(Tps65185::kLowerTries, [&lower] { return lower(kTpsVcomControl | kTpsPowerUp | kMotor); }, wait);
  if (awake) {
    beforeSleep();
  }
  return TryAgain(Tps65185::kLowerTries, [&lower] { return lower(kTpsLines | kMotor); }, wait);
}

// Returns what the board writes to port 0's outputs when its sleep ends, given
// the outputs before the sleep. The TPS65185 and the motor stay off.
constexpr std::uint8_t OutputsAfterSleep(std::uint8_t found) noexcept {
  return static_cast<std::uint8_t>(unsigned{found} & ~(kTpsLines | kMotor));
}
// Returns what the board writes to port 0's configuration when its sleep ends,
// given the configuration before the sleep. The TPS65185's lines stay outputs,
// because the expander pulls an input up.
constexpr std::uint8_t ConfigurationAfterSleep(std::uint8_t found) noexcept {
  return static_cast<std::uint8_t>(unsigned{found} & ~kTpsLines);
}

}  // namespace metalio4plus

}  // namespace bn::hw
