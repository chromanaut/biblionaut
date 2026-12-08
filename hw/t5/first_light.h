#pragma once

// First light on the T5's panel: it tries the panel's voltages, then
// frames, then pictures, one step at a time, each on a press of the user
// key, while the owner watches (docs/t5.md, First light). The firmware
// includes it only when built with -DBN_T5_FIRST_LIGHT=ON. It runs at
// start, before the application, and returns when it finishes or when BOOT
// is pressed, with the panel's voltages down and the chip asleep.

namespace bn::hw {

void RunT5FirstLight() noexcept;

}  // namespace bn::hw
