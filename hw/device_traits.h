#pragma once

#include <cstdint>

#include "core/power.h"

namespace bn::hw {

// A panel's kind. A kPlanes panel has a controller chip that keeps two planes
// (PlanePanel). The processor itself drives a kLevels panel, to four levels
// (LevelPanel).
enum class PanelKind : std::uint8_t { kPlanes, kLevels };

// The fixed facts of a device, which the firmware and the desktop share. A port
// reports the parts that it must detect, such as a light or PSRAM.
struct DeviceTraits {
  PanelKind kind = PanelKind::kPlanes;
  std::uint16_t pixelsPerInch = 217;  // The X4's value, also used for an unknown board.
  bool buttonRow = false;
  core::PowerControls power{};
};

}  // namespace bn::hw
