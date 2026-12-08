#pragma once

#include <cstdint>

// The T5's warm front light: a PT4103 LED driver with its enable on GPIO 11,
// dimmed by a PWM at or below about 1 kHz, as LilyGo's pin map specifies
// (THIRD_PARTY.md). It starts at the level the firmware was built with,
// -DBN_T5_LIGHT=PERCENT. A touch that slides along the top of the page sets
// the level, and the key below the panel turns the light off and on again
// (hw/t5/input.cpp, docs/t5.md, The light).

namespace bn::hw {

// Sets up the PWM and sets the light to `thousandths` of its full current.
// Call it once, at start. Returns false if the PWM could not be set up.
bool StartT5Light(std::uint16_t thousandths) noexcept;

// Sets the light to `thousandths` of its full current (at most 1000); 0 is
// off. Does nothing before StartT5Light(). Call it from one task only.
void SetT5Light(std::uint16_t thousandths) noexcept;

// Turns the light off if it is on. If it is off, turns it on again at the
// last level above zero that it was set to. Returns the new level. Call it
// from the same task.
std::uint16_t ToggleT5Light() noexcept;

}  // namespace bn::hw
