#pragma once

#include <driver/gpio.h>

#include "s3panel/panel_bus.h"

// The T5's panel lines (s3panel/panel_bus.h).
//
// The data are on GPIO 5, 6, 7, 15, 16, 17, 18 and 8 (D0 to D7), the source
// driver's clock (CKH) on GPIO 4 and its start line (STH) on GPIO 41. The
// latch (LE) is on GPIO 42, the gate driver's clock (CKV) on 48 and its
// start (STV) on 45. The bus's data-or-command line is on GPIO 46, which on
// this board goes only to the select line of a radio that the Lite does not
// have: the bus holds it high, where a radio would ignore it. This
// arrangement follows M5GFX for this panel, which the T5S3-Reader uses to
// drive this board (THIRD_PARTY.md).
//
// The lines are driven only while the panel's 3.3 V is on
// (t5/panel_power.h).

namespace bn::hw {

inline constexpr S3PanelPins kT5PanelPins{
    .data = {GPIO_NUM_5, GPIO_NUM_6, GPIO_NUM_7, GPIO_NUM_15, GPIO_NUM_16, GPIO_NUM_17, GPIO_NUM_18, GPIO_NUM_8},
    .sourceClock = GPIO_NUM_4,
    .sourceStart = GPIO_NUM_41,
    .dataOrCommand = GPIO_NUM_46,
    .latch = GPIO_NUM_42,
    .gateClock = GPIO_NUM_48,
    .gateStart = GPIO_NUM_45,
};

}  // namespace bn::hw
