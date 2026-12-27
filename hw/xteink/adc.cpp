#include "xteink/adc.h"

#include <esp_err.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

namespace bn::hw {

namespace {

// Both are set before the first pin is ready to be read, and never change
// afterward. The lock is held for one reading at a time.
adc_oneshot_unit_handle_t unit = nullptr;
SemaphoreHandle_t lock = nullptr;
StaticSemaphore_t lockBuffer;

// Creates the lock and the converter, unless they exist.
bool CreateUnit() noexcept {
  if (lock == nullptr) {
    lock = xSemaphoreCreateMutexStatic(&lockBuffer);
  }
  if (lock == nullptr) {
    return false;
  }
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
  (void)xSemaphoreTake(lock, portMAX_DELAY);
  const bool read = adc_oneshot_read(unit, channel, &reading) == ESP_OK;
  (void)xSemaphoreGive(lock);
  return read;
}

}  // namespace bn::hw
