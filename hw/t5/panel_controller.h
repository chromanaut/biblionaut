#pragma once

#include "s3panel/panel_controller.h"

namespace bn::hw {

// Returns the controller of the T5's panel, with the T5's pins (t5/panel_bus.h)
// and power chip (t5/panel_power.h). Its Start() fails on any other board.
// Every refresh switches on the panel's high voltages (docs/t5.md, The panel).
S3PanelController& T5Panel() noexcept;

}  // namespace bn::hw
