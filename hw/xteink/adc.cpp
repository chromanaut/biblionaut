#include "xteink/adc.h"

#include <esp_err.h>

#include "esp32/mutex.h"

namespace bn::hw {

namespace {

// XteinkAdcUse() sets this once, before any task reads a pin.
adc_oneshot_unit_handle_t unit = nullptr;
// Allows one reading at a time.
Mutex mutex;

// Creates the converter if it does not exist.
bool CreateUnit() noexcept {
  for (int attempt = 0; unit == nullptr && attempt < 2; ++attempt) {
    adc_oneshot_unit_init_cfg_t config = {};
    config.unit_id = ADC_UNIT_1;
    if (adc_oneshot_new_unit(&config, &unit) != ESP_OK) {
      unit = nullptr;
    }
  }
  return unit != nullptr;
}

}  // namespace

bool XteinkAdcUse(adc_channel_t channel) noexcept {
  if (!CreateUnit()) {
    return false;
  }
  adc_oneshot_chan_cfg_t config = {};
  config.atten = ADC_ATTEN_DB_12;
  config.bitwidth = ADC_BITWIDTH_DEFAULT;
  for (int attempt = 0; attempt < 2; ++attempt) {
    if (adc_oneshot_config_channel(unit, channel, &config) == ESP_OK) {
      return true;
    }
  }
  return false;
}

bool XteinkAdcRead(adc_channel_t channel, int& reading) noexcept {
  if (unit == nullptr) {
    return false;
  }
  const MutexLock lock(mutex);
  return adc_oneshot_read(unit, channel, &reading) == ESP_OK;
}

}  // namespace bn::hw
