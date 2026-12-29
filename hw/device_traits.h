#pragma once

#include <cstdint>

#include "core/power.h"

namespace bn::hw {

// The firmware and simulator share these hardware facts. Optional drivers and
// live readings come from the ports, including how much PSRAM is usable.
enum class PanelKind : std::uint8_t { kPlanes, kLevels };

struct DeviceTraits {
  PanelKind kind = PanelKind::kPlanes;
  std::uint16_t pixelsPerInch = 217;  // Use X4 sizing if the board is unknown.
  bool buttonRow = false;
  core::PowerControls power{};
};

}  // namespace bn::hw
