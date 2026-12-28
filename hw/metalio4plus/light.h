#pragma once

#include "core/light.h"

// The E-Ink 4 Plus's front light, of two colors: the cool one's YX6016N LED
// driver is enabled from GPIO 6 and the warm one's from GPIO 7, and the
// LED PWM unit dims each at 19.5 kHz, close to the 20 kHz of Metalio's firmware
// (THIRD_PARTY.md), also while the chip sleeps lightly (esp32/light_pwm.h).
// Metalio's firmware caps each color's duty at 10% of the period, and so does
// this one: the light's full current (core::kLightWhole) is that duty. The
// colors mix by the light's warmth as hw/light_mix.h describes.
//
// The light starts off, at half warmth, until a screen sets it. The
// application's task sets it, and the power port's Sleep() turns it off in
// the same task, but each change holds a FreeRTOS mutex all the same
// (hw/light_level.h), so that a second task could use the light safely.

namespace bn::hw {

// Sets up the PWM with the light off. Call it once, at start, before
// anything uses the light. Returns false on another board, or if the PWM
// could not be set up: the light's pins are then left alone, or held low.
bool StartMetalio4PlusLight() noexcept;

// The light, for a screen to set; null before StartMetalio4PlusLight() has
// succeeded.
core::Light* Metalio4PlusLight() noexcept;

// Turns the light off and holds its pins low, for the device's sleep. The
// hold outlasts a restart of the chip, and StartMetalio4PlusLight() releases
// it.
void HoldMetalio4PlusLightLow() noexcept;

}  // namespace bn::hw
