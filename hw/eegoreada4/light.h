#pragma once

#include "core/light.h"

namespace bn::hw {

// Call once during board bring-up. Leave the LEDs off. The Lite has no
// light, so it keeps the same menus as before.
void StartEegoreadLight() noexcept;
core::Light* EegoreadLight() noexcept;

// Shut the driver down before USB sleep or power off. Only a restart can
// turn the light back on after this.
void ParkEegoreadLight() noexcept;

}  // namespace bn::hw
