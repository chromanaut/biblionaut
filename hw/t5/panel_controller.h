#pragma once

#include "s3panel/panel_controller.h"

// The T5's panel: an S3PanelController (s3panel/panel_controller.h) on the
// T5's pins (t5/panel_bus.h), powered by its TPS65185 (t5/panel_power.h).
//
// The TPS65185 also switches the panel's 3.3 V, so the supply brings every
// voltage up before the bus drives the panel's lines. Once the lines are
// driven, it enables the panel's drivers (OE) and raises MODE; if those
// lines floated, the gate driver's clock could select rows at random.
// Every refresh spends about 33 ms to bring the voltages up. They go down
// after it, which takes about 180 ms, and only a refresh requested meanwhile
// waits for that.
//
// The panel is turned a quarter clockwise in the T5 as it is held: the
// panel's first row is the right edge, and its first column the top.

namespace bn::hw {

// The one T5 panel. It works only on a T5: Start() fails on any other
// board.
S3PanelController& T5Panel() noexcept;

}  // namespace bn::hw
