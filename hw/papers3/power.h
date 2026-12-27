#pragma once

#include "core/power.h"

namespace bn::hw {

// The PaperS3's power port (hw/papers3/power.cpp): it reads the battery's
// voltage on an analog pin, whether USB power is present and whether the
// battery is charging. On battery it sleeps by asking the PMS150G to
// switch the board off. It returns useful values only after kPaperS3Board.Found()
// (papers3/board.h) has detected a PaperS3.
core::Power& PaperS3Power() noexcept;

// Whether the charger reports that it is charging the battery.
bool PaperS3Charging() noexcept;

// USB power counts as present above this voltage on USB_DET, clear of
// the 0 V without USB power and well below the measured 0.29 V with it.
inline constexpr int kPaperS3UsbPresentMv = 100;

// The voltage on the pin that detects USB power (USB_DET, GPIO5), in
// millivolts, or -1 if the converter cannot read it.
int PaperS3UsbDetectMillivolts() noexcept;

}  // namespace bn::hw
