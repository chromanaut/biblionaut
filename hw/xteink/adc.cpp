#include "xteink/adc.h"

#include <esp_err.h>

namespace bn::hw {

adc_oneshot_unit_handle_t XteinkAdc() noexcept {
  static adc_oneshot_unit_handle_t unit = nullptr;
  for (int attempt = 0; unit == nullptr && attempt < 2; ++attempt) {
    adc_oneshot_unit_init_cfg_t config = {};
    config.unit_id = ADC_UNIT_1;
    if (adc_oneshot_new_unit(&config, &unit) != ESP_OK) {
      unit = nullptr;
    }
  }
  return unit;
}

bool XteinkAdcUse(adc_channel_t channel) noexcept {
  adc_oneshot_unit_handle_t unit = XteinkAdc();
  if (unit == nullptr) {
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

}  // namespace bn::hw
