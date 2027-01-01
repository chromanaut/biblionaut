#pragma once

#include "core/power.h"

namespace bn::hw {

// Returns the PaperS3's power port (docs/papers3.md, Power). On another board,
// its Start() fails, it reports no battery, and SwitchOff() does nothing. Until
// Start() has succeeded, the functions below return false and -1.
core::Power& PaperS3Power() noexcept;

// Returns whether the charger is charging the battery.
bool PaperS3Charging() noexcept;

// The voltage on USB_DET above which USB power counts as present. The pin
// measured 0 V without USB power and about 0.29 V with it.
inline constexpr int kPaperS3UsbPresentMv = 100;

// Returns the voltage on USB_DET (GPIO5) in millivolts, or -1 if the converter
// cannot read it.
int PaperS3UsbDetectMillivolts() noexcept;

}  // namespace bn::hw
