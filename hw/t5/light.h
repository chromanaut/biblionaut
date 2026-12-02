#pragma once

#include <cstdint>

// The T5's warm front light: a PT4103 LED driver, whose enable is GPIO 11,
// dimmed by a PWM at or below about 1 kHz, as LilyGo's pin map gives it
// (THIRD_PARTY.md). It starts at the light a firmware was built with,
// -DBN_T5_LIGHT=PERCENT; a touch sliding along the top of the page sets it,
// and the key below the panel turns it off and on again (hw/t5/input.cpp,
// docs/t5.md, The light).

namespace bn::hw {

// Sets the PWM up and the light at `thousandths` of its full current.
// Called once, at start. False if the PWM would not be set up.
bool StartT5Light(std::uint16_t thousandths) noexcept;

// The light at `thousandths` of its full current (1000 at the most); 0 is
// off. Nothing before StartT5Light(). Called from one task.
void SetT5Light(std::uint16_t thousandths) noexcept;

// Off if it is on; on again, at what it was last set to above none, if it
// is off. Returns what it is now. Called from the same task.
std::uint16_t ToggleT5Light() noexcept;

}  // namespace bn::hw
