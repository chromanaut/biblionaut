#pragma once

namespace bn::hw {

// Stops reading the E-Ink 4 Plus's keys and touch panel, for the device's sleep
// (metalio4plus/power.cpp), and ends a buzz. When this returns, the input's
// timer no longer uses the I2C bus. Call it from the task that started
// the input. The input starts again only after a restart.
void StopMetalio4PlusInput() noexcept;

}  // namespace bn::hw
