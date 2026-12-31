#pragma once

#include <driver/i2c_master.h>

#include <cstdint>

#include "metalio4plus/board.h"
#include "parts/tca9555.h"

// The sleep of the E-Ink 4 Plus's touch controller, an FT6336U. The board puts
// it into hibernation as it parks for sleep, and resets it as it wakes
// (metalio4plus/board.h), because only a reset ends the hibernation.
//
// The controller starts slowly. On the device it acknowledged its address at
// once after a reset, but returned its chip ID only 1.58 s after it. A wake
// does not wait for that: the chip restarts at once, and the input of the
// firmware that then starts looks for the controller until it answers
// (metalio4plus/input.cpp). Nothing in that start resets the controller again.
//
// For the power port's task only.

namespace bn::hw::metalio4plus {

inline constexpr std::uint8_t kTouch = 0x38;
// The register of its chip ID, and an FT6336U's.
inline constexpr std::uint8_t kTouchChipId = 0xA3;
inline constexpr std::uint8_t kFt6336uId = 0x64;

// Resets the touch controller with a pulse on P12 of the expander, and puts the
// line back as it was. The modem and the camera share the line. The pulse lasts
// at least the 5 ms that the controller needs, and at most 20 ms on the
// firmware's tick of 10 ms. The controller has not started when this returns.
// Returns false if the expander did not take a change.
[[nodiscard]] bool ResetTouch(Tca9555& expander) noexcept;

// Puts the touch controller into hibernation, and records in `park` how that
// went. A controller that does not return its chip ID, as one in hibernation
// would not, is reset first, and gets up to 2.5 s to return it.
void HibernateTouch(i2c_master_bus_handle_t bus, Tca9555& expander, ParkedBoard& park) noexcept;

}  // namespace bn::hw::metalio4plus
