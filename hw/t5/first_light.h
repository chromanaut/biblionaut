#pragma once

// First light on the T5's panel: its voltages, then frames, then pictures,
// a step at a time, each on a press of the user key, with the owner
// watching (docs/t5.md, First light). Built in only with
// -DBN_T5_FIRST_LIGHT=ON; it runs at start, before the application, and
// returns when it is done or BOOT is pressed, with the panel's voltages
// down and the chip asleep.

namespace bn::hw {

void RunT5FirstLight() noexcept;

}  // namespace bn::hw
