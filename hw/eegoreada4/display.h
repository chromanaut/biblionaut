#pragma once

#include "hw/plane_controller.h"

namespace bn::hw {

// The panel of the Eegoread A4 and A4 Lite (eegoreada4/display.cpp). On any
// other board its Start() fails, and it touches no pin.
PlaneController& EegoreadA4Panel() noexcept;

}  // namespace bn::hw
