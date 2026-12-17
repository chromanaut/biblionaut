#pragma once

#include <esp_adc/adc_oneshot.h>

// The analog converter of the Xteink devices. The firmware reads their
// buttons on two of its pins and the X4's battery voltage on another, all on
// the same unit, so this file creates the unit once and every reader uses it.

namespace bn::hw {

// The converter, shared after the first successful creation. Creation and
// channel setup each get one retry. A later call can try again on failure.
adc_oneshot_unit_handle_t XteinkAdc() noexcept;

// Configures one of its pins for reading over the converter's widest range
// of voltage, which both the buttons' resistor chains and the battery's
// divider need. Returns false if the pin cannot be read.
bool XteinkAdcUse(adc_channel_t channel) noexcept;

}  // namespace bn::hw
