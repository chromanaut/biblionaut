#include <cstdint>
#include <string_view>

#include "core/power.h"
#include "device_config.h"
#include "device_power.h"
#include "device_traits.h"
#include "hw/platform.h"
#include "hw/refresh_policy.h"
#include "hw/refresh_trials.h"

namespace bn::hw {

core::PowerControls DevicePower::Controls() const noexcept { return SystemDevice().traits.power; }

const char* DeviceName() noexcept { return SystemDevice().name; }

std::uint16_t PanelDensity() noexcept { return SystemDevice().traits.pixelsPerInch; }

bool HasButtonRow() noexcept { return SystemDevice().traits.buttonRow; }

RefreshTrials SystemRefreshTrials() noexcept { return SystemDevice().trials; }

// Only a panel with planes can wait for a queued turn. An unknown trial leaves
// the device's policy unchanged. Every trial leaves `fastChapters` off, so
// "both" on an X4 is the X4's own policy with a half refresh after a turn into
// another chapter.
RefreshPolicy RefreshFor(const DeviceConfig& device, std::string_view trial) noexcept {
  if (device.trials.profile == nullptr || !device.trials.policy ||
      (trial != "baseline" && trial != "books" && trial != "turns" && trial != "both")) {
    return device.defaults;
  }
  const bool wait = device.traits.kind == PanelKind::kPlanes && (trial == "turns" || trial == "both");
  return {.turnWaitUs = wait ? kTurnWaitUs : 0,
          .fastBookSelection = trial == "books" || trial == "both",
          .halfAtStart = device.defaults.halfAtStart};
}

}  // namespace bn::hw
