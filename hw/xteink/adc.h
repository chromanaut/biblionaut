#pragma once

#include <esp_adc/adc_oneshot.h>

// The analog converter of the Xteink devices. The buttons of both devices and
// the X4's battery are on the same unit, so this file creates the unit once for
// all of its users.
//
// ESP-IDF's timer task reads the buttons, and the application's task reads the
// battery. The unit rejects a reading while it makes another, so
// XteinkAdcRead() holds a lock for each reading.

namespace bn::hw {

// Configures a pin for reading over the converter's widest range of voltage.
// The first call creates the converter. Call it only from the application's
// task. Returns false if creating the converter or configuring the pin fails
// twice. A later call tries again.
bool XteinkAdcUse(adc_channel_t channel) noexcept;

// Reads a pin that XteinkAdcUse() has configured. Any task may call it. If
// another task is reading, it waits for that reading to end. Returns false, and
// leaves `reading` unchanged, if the converter made no reading.
bool XteinkAdcRead(adc_channel_t channel, int& reading) noexcept;

}  // namespace bn::hw
