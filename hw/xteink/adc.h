#pragma once

#include <esp_adc/adc_oneshot.h>

// The analog converter of the Xteink devices. The firmware reads their
// buttons on two of its pins and the X4's battery voltage on another, all on
// the same unit, so this file creates the unit once and every reader uses it.
//
// The buttons are read in ESP-IDF's timer task and the battery in the
// application's, and the unit rejects a reading while it makes another. So a
// lock admits one reading at a time (XteinkAdcRead()). The rest is called from
// the application's task only.

namespace bn::hw {

// Configures one of the converter's pins for reading over its widest range
// of voltage, which both the buttons' resistor chains and the battery's
// divider need. The first call creates the converter. Creation and channel
// setup each get one retry, and a later call can try again. Returns false if
// the pin cannot be read.
bool XteinkAdcUse(adc_channel_t channel) noexcept;

// Reads one pin that XteinkAdcUse() has configured, from any task. If another
// task is reading, it waits for that one reading to end. Returns false, and
// leaves `reading` as it was, if the converter made no reading.
bool XteinkAdcRead(adc_channel_t channel, int& reading) noexcept;

}  // namespace bn::hw
