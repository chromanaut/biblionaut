#include <string_view>

#include "core/display.h"
#include "hw/plane_panel.h"
#include "hw/platform.h"

namespace bn::hw {

namespace {

// On the X4 and the X3: the panel over the controller that the port provides.
// The desktop chooses its own panel by the device it simulates
// (hw/desktop/display.cpp).
PlanePanel& Panel() noexcept {
  static PlanePanel instance(SystemPlaneController(), SystemClock(),
                             std::string_view(PortName()) == "x4" ? PlanePanel::kX4TurnWaitUs : 0);
  return instance;
}

}  // namespace

core::Display& SystemDisplay() noexcept { return Panel(); }

void CheckPanelPlanes() noexcept { Panel().CheckPlanes(); }

}  // namespace bn::hw
