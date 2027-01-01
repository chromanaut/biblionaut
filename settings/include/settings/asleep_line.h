#pragma once

#include <string_view>

#include "core/power.h"

namespace bn::reader {

// The text on the screen while the device sleeps, or while it is off because
// the battery was empty (App::SwitchOffIfLow()). It has a title, and then tells
// the reader how to start the device. The plain page shows the two parts
// separately.
inline constexpr std::string_view kAsleepLine = "Asleep. Hold the power button to wake.";
inline constexpr std::string_view kBatteryEmptyLine =
    "Battery empty. Charge the device, then hold the power button to start.";

constexpr std::string_view AsleepTitle(bool batteryEmpty) noexcept { return batteryEmpty ? "Battery empty" : "Asleep"; }

constexpr std::string_view AsleepLine(core::WakeGesture wake, bool batteryEmpty) noexcept {
  const bool press = wake == core::WakeGesture::kPress;
  if (batteryEmpty) {
    return press ? "Battery empty. Charge the device, then press the power button to start." : kBatteryEmptyLine;
  }
  return press ? "Asleep. Press the power button to wake." : kAsleepLine;
}

// Returns AsleepLine() without its title.
constexpr std::string_view AsleepInstruction(core::WakeGesture wake, bool batteryEmpty) noexcept {
  std::string_view line = AsleepLine(wake, batteryEmpty);
  line.remove_prefix(AsleepTitle(batteryEmpty).size() + std::string_view(". ").size());
  return line;
}

}  // namespace bn::reader
