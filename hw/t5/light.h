#pragma once

#include <cstdint>

#include "core/light.h"

// The T5's warm front light: a PT4103 LED driver with its enable on GPIO 11,
// dimmed by a PWM at or below about 1 kHz, as LilyGo's pin map specifies
// (THIRD_PARTY.md), also while the chip sleeps lightly (esp32/light_pwm.h).
// It starts at the level the firmware was built with, -DBN_T5_LIGHT=PERCENT.
// The application sets it from the menu or toggles it when the reader holds
// the key below the panel (docs/t5.md).
// Both operations use the same hw::LightLevel under a FreeRTOS mutex.

namespace bn::hw {

// Sets up the PWM and sets the light to `thousandths` of its full current.
// Call it once, at start, before any task uses the light. Returns false if
// the PWM could not be set up: the light then stays off, and the calls below
// do nothing.
bool StartT5Light(std::uint16_t thousandths) noexcept;

// The light, for a screen to set; null before StartT5Light() has succeeded.
core::Light* T5Light() noexcept;

// Turns the light off and ignores the key until the next boot.
void StopT5Light() noexcept;

}  // namespace bn::hw
