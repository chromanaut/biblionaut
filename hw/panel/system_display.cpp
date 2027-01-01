#include "core/display.h"
#include "hw/plane_panel.h"
#include "hw/platform.h"
#include "hw/refresh_policy.h"

namespace bn::hw {

namespace {

// The panel of every device whose controller keeps two planes. The desktop
// chooses its panel according to the device that it simulates
// (hw/desktop/display.cpp).
PlanePanel& Panel() noexcept {
  static PlanePanel instance(SystemPlaneController(), SystemClock(), SystemRefreshPolicy().turnWaitUs);
  return instance;
}

}  // namespace

core::Display& SystemDisplay() noexcept { return Panel(); }

void CheckPanelPlanes() noexcept { Panel().CheckPlanes(); }

}  // namespace bn::hw
