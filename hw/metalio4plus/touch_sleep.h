#pragma once

#include <driver/i2c_master.h>

#include <cstdint>

#include "metalio4plus/board.h"
#include "parts/tca9555.h"

// The sleep of the E-Ink 4 Plus's touch controller, an FT6336U. The park puts
// the controller into hibernation, and the wake resets it
// (metalio4plus/board.h), because only a reset ends the hibernation.
//
// On a device, the controller acknowledged its address immediately after a
// reset, but returned its chip ID only 1.58 s later. A wake does not wait for
// that. The chip restarts, and the input then looks for the controller until it
// answers (metalio4plus/input.cpp).
//
// Only the power port's task may call these functions.

namespace bn::hw::metalio4plus {

inline constexpr std::uint8_t kTouch = 0x38;
// The register of the chip ID, and an FT6336U's chip ID.
inline constexpr std::uint8_t kTouchChipId = 0xA3;
inline constexpr std::uint8_t kFt6336uId = 0x64;

// Resets the touch controller, the modem, and the camera with a pulse on P12 of
// the expander, and restores the line. The pulse lasts for at least the 5 ms
// that the controller needs. The controller has not started when this returns.
// Returns false if the expander rejected a change.
[[nodiscard]] bool ResetTouch(Tca9555& expander) noexcept;

// Puts the touch controller into hibernation, and records the result in `park`.
// If the controller does not return its chip ID, as in hibernation, resets it
// first, and waits for the chip ID for up to kStartMs (2.5 s).
void HibernateTouch(i2c_master_bus_handle_t bus, Tca9555& expander, ParkedBoard& park) noexcept;

}  // namespace bn::hw::metalio4plus
