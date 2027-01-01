#pragma once

namespace bn::hw {

// Tests the T5's panel, its voltages first, in steps that each wait for a press
// of the user key (docs/t5.md, First light). It switches on the panel's high
// voltages, so run it only while the device's owner is watching.
//
// Call it at start, before the application uses the panel, and only in a
// firmware built with -DBN_T5_FIRST_LIGHT=ON. It returns when it finishes, when
// a step fails, or when someone presses BOOT. The panel's voltages are then
// down, and the power chip is asleep.
void RunT5FirstLight() noexcept;

}  // namespace bn::hw
