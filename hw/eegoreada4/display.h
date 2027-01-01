#pragma once

#include "hw/plane_controller.h"

namespace bn::hw {

// Returns the panel of the Eegoread A4 and A4 Lite (docs/eegoreada4.md, The
// panel). On any other board, its Start() fails without touching a pin.
PlaneController& EegoreadA4Panel() noexcept;

}  // namespace bn::hw
