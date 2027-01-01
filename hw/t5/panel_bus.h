#pragma once

#include <driver/gpio.h>

#include "s3panel/panel_bus.h"

namespace bn::hw {

// The pins of the T5's panel (s3panel/panel_bus.h), from LilyGo's pin map
// (THIRD_PARTY.md). The bus drives them only while the panel's 3.3 V is on
// (t5/panel_power.h).
//
// The bus needs a data-or-command line, although the panel has none. GPIO 46,
// which the T5S3-Reader project uses for it, reaches only the select line of a
// radio that the Lite does not have. The bus holds it high, so a radio would
// ignore it.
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
