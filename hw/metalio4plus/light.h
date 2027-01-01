#pragma once

#include "core/light.h"

// The E-Ink 4 Plus's front light, which mixes a cool and a warm color
// (hw/light_mix.h). One YX6016N LED driver lights each color, and the chip's
// LED PWM unit dims them, also in light sleep (esp32/light_pwm.h).
// docs/metalio4plus.md (The front light) explains the PWM and its limit: never
// drive either color for more than a tenth of the period.
//
// The light starts off, at half warmth. The application's task sets it, and the
// power port's Sleep() turns it off in the same task. Each change also holds a
// FreeRTOS mutex (hw/light_level.h), so a second task could use the light
// safely.
//
// The firmware cannot tell a device with a light from one without, so the build
// states which one it is for (-DBN_METALIO4PLUS_LIGHT=OFF).

namespace bn::hw {

// Sets up the PWM with the light off. `fitted` states whether the device has a
// light. Call it once, at start, before anything uses the light. Returns false
// on another board, whose pins it leaves alone. Also returns false, and holds
// the light's pins low, if the device has no light or the PWM could not be set
// up.
bool StartMetalio4PlusLight(bool fitted) noexcept;

// Returns the light, which the screens set, or null unless
// StartMetalio4PlusLight() has succeeded.
core::Light* Metalio4PlusLight() noexcept;

// Turns the light off and holds its pins low, for the device's sleep. The hold
// outlasts a restart of the chip. StartMetalio4PlusLight() releases it.
void HoldMetalio4PlusLightLow() noexcept;

}  // namespace bn::hw
