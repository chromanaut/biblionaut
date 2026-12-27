#pragma once

#include <string_view>

#include "core/power.h"

namespace bn::reader {

// The line that a screen of the reader shows while the device sleeps: that it
// is asleep, and how to wake it.
inline constexpr std::string_view kAsleepLine = "Asleep. Hold the power button to wake.";
constexpr std::string_view AsleepLine(core::WakeGesture wake) noexcept {
  return wake == core::WakeGesture::kPress ? "Asleep. Press the power button to wake." : kAsleepLine;
}

}  // namespace bn::reader
