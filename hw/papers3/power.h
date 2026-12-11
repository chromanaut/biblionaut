#pragma once

#include "core/power.h"

namespace bn::hw {

// The PaperS3's power port (hw/papers3/power.cpp): it reads the battery's
// voltage on an analog pin, whether USB power is present and whether the
// battery is charging. It returns useful values only after IsPaperS3()
// (papers3/board.h) has detected a PaperS3.
core::Power& PaperS3Power() noexcept;

// Whether the charger reports that it is charging the battery.
bool PaperS3Charging() noexcept;

// The voltage on the pin that detects USB power (USB_DET, GPIO5), in
// millivolts, or -1 if the converter cannot read it.
int PaperS3UsbDetectMillivolts() noexcept;

}  // namespace bn::hw
