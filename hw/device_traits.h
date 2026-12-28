#pragma once

#include <cstdint>

#include "core/power.h"

namespace bn::hw {

// The firmware and simulator share these hardware facts. Optional drivers and
// live readings come from the ports, including how much PSRAM is usable.
enum class PanelKind : std::uint8_t { kPlanes, kLevels };

struct DeviceTraits {
  PanelKind kind = PanelKind::kPlanes;
  bool buttonRow = false;
  core::PowerControls power{};
};

}  // namespace bn::hw
