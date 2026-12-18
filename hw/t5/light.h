#pragma once

#include <cstdint>

#include "core/light.h"

// The T5's warm front light: a PT4103 LED driver with its enable on GPIO 11,
// dimmed by a PWM at or below about 1 kHz, as LilyGo's pin map specifies
// (THIRD_PARTY.md). It starts at the level the firmware was built with,
// -DBN_T5_LIGHT=PERCENT, until a screen sets it (core/light.h), and the key
// below the panel turns it off and on again (hw/t5/input.cpp, docs/t5.md,
// The light).
//
// The application's task sets the light through T5Light(), and the task
// that reads the buttons toggles it with ToggleT5Light(). Both go through
// one hw::LightLevel, under a FreeRTOS mutex (hw/light_level.h).

namespace bn::hw {

// Sets up the PWM and sets the light to `thousandths` of its full current.
// Call it once, at start, before any task uses the light. Returns false if
// the PWM could not be set up: the light then stays off, and the calls below
// do nothing.
bool StartT5Light(std::uint16_t thousandths) noexcept;

// The light, for a screen to set; null before StartT5Light() has succeeded.
core::Light* T5Light() noexcept;

// Turns the light off if it is on. If it is off, turns it on again at the
// last level above zero that it was set to. Returns the new level.
std::uint16_t ToggleT5Light() noexcept;

// Turns the light off and ignores the key until the next boot.
void StopT5Light() noexcept;

}  // namespace bn::hw
