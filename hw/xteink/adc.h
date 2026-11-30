#pragma once

#include <esp_adc/adc_oneshot.h>

// The analogue converter of the Xteink devices. Their buttons are read on
// two of its pins, and the X4's battery's voltage on another, all of the
// one unit: so the unit is made once, here, and all go through it.

namespace bn::hw {

// The converter, made at the first call. Null if it could not be made.
adc_oneshot_unit_handle_t XteinkAdc() noexcept;

// Sets one of its pins up to be read, over the widest range of voltage the
// converter has: the buttons' chains and the battery's divider both need
// it. Returns false if the pin cannot be read.
bool XteinkAdcUse(adc_channel_t channel) noexcept;

}  // namespace bn::hw
