#include "core/display.h"

#include <cstdlib>
#include <string>

#include "desktop/device_profile.h"
#include "desktop/sim_display.h"
#include "device_config.h"
#include "device_traits.h"
#include "hw/level_panel.h"
#include "hw/plane_controller.h"
#include "hw/plane_panel.h"
#include "hw/platform.h"
#include "hw/refresh_policy.h"

namespace bn::hw {

namespace {

// The display that drives the simulated panel. Planes() is for a panel of
// planes, as on the X4 and the X3, and Levels() is for a panel of levels, as on
// the T5.
PlanePanel& Planes() noexcept {
  static PlanePanel instance(SystemPlaneController(), SystemClock(), SystemRefreshPolicy().turnWaitUs);
  return instance;
}

LevelPanel& Levels() noexcept {
  static LevelPanel instance(SystemSimDisplay().AsLevelController(), SystemClock());
  return instance;
}

bool OfLevels() noexcept { return SystemDevice().traits.kind == PanelKind::kLevels; }

}  // namespace

RefreshPolicy SystemRefreshPolicy() noexcept {
  static const RefreshPolicy kPolicy = [] {
    // NOLINTNEXTLINE(concurrency-mt-unsafe): read once before other threads start.
    const char* trial = std::getenv("BN_REFRESH_TRIAL");
    return RefreshFor(SystemDevice(), trial != nullptr ? trial : "");
  }();
  return kPolicy;
}

SimDisplay& SystemSimDisplay() noexcept {
  // NOLINTBEGIN(concurrency-mt-unsafe): read once, before any other thread exists.
  const char* prefix = std::getenv("BN_DISPLAY_OUT");
  const char* speedText = std::getenv("BN_DISPLAY_SPEED");
  // Whether the saved pictures include ghosts (PanelGhosts).
  const bool ghosts = std::getenv("BN_DISPLAY_GHOSTS") != nullptr;
  // NOLINTEND(concurrency-mt-unsafe)
  // The speed of the simulated panel, as a multiple of a real panel's.
  const long speed = speedText != nullptr ? std::strtol(speedText, nullptr, 10) : 1;
  static SimDisplay instance(SystemClock(), ChosenDevice(), prefix != nullptr ? prefix : "",
                             speed >= 1 ? static_cast<std::uint32_t>(speed) : 1);
  if (ghosts) {
    instance.SaveGhosts();
  }
  return instance;
}

// Returns the simulated panel. If the device's panel has levels, this
// controller rejects every write, read, and refresh, as AbsentPlanes does in
// such a device's firmware (hw/s3panel/absent_panel.h).
hw::PlaneController& SystemPlaneController() noexcept { return SystemSimDisplay(); }

core::Display& SystemDisplay() noexcept {
  if (OfLevels()) {
    return Levels();
  }
  return Planes();
}

// A LevelPanel has no planes to check.
void CheckPanelPlanes() noexcept {
  if (!OfLevels()) {
    Planes().CheckPlanes();
  }
}

}  // namespace bn::hw
