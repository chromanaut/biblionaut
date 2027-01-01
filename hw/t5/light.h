#pragma once

#include <cstdint>

#include "core/light.h"

// The T5's front light: a PT4103 LED driver that a PWM dims (docs/t5.md, The
// light). Any task may use the light after StartT5Light() returns.

namespace bn::hw {

// Sets up the PWM and sets the light to `thousandths` of its full current. Call
// it once, at start, before any task uses the light. Returns false if it fails.
// The light then stays off, T5Light() returns null, and StopT5Light() does
// nothing.
bool StartT5Light(std::uint16_t thousandths) noexcept;

// Returns the light, or null if StartT5Light() has not succeeded or
// StopT5Light() has stopped the light.
core::Light* T5Light() noexcept;

// Switches the light off until the next start. Later changes do nothing.
void StopT5Light() noexcept;

}  // namespace bn::hw
