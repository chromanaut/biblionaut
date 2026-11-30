#include "core/display.h"
#include "hw/plane_panel.h"
#include "hw/platform.h"

namespace bn::hw {

namespace {

// The same on the desktop and on a device: the panel over the controller
// the port gives.
PlanePanel& Panel() noexcept {
  static PlanePanel instance(SystemPlaneController(), SystemClock());
  return instance;
}

}  // namespace

core::Display& SystemDisplay() noexcept { return Panel(); }

void CheckPanelPlanes() noexcept { Panel().CheckPlanes(); }

}  // namespace bn::hw
