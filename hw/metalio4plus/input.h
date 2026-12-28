#pragma once

namespace bn::hw {

// Stops reading the E-Ink 4 Plus's keys and touch panel, for the device's
// sleep (metalio4plus/power.cpp), and ends a buzz under way. When it returns,
// the input's timer uses the I2C bus no more. Call it from the task that
// started the input; nothing reads the input again until a restart.
void StopMetalio4PlusInput() noexcept;

}  // namespace bn::hw
