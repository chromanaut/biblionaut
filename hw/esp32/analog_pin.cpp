#include "esp32/analog_pin.h"

#include <esp_adc/adc_cali_scheme.h>
#include <esp_err.h>

#include <algorithm>
#include <climits>
#include <cstdint>

#include "esp32/mutex.h"

namespace bn::hw {

namespace {

constexpr adc_atten_t kWidestRange = ADC_ATTEN_DB_12;
constexpr int kHighestReading = 4095;
// The number of readings in one measurement of a battery.
constexpr int kBatteryReadings = 64;

// StartAnalogPin() sets this once, before any task reads a pin.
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

bool StartAnalogPin(adc_channel_t channel) noexcept {
  if (!CreateUnit()) {
    return false;
  }
  adc_oneshot_chan_cfg_t config = {};
  config.atten = kWidestRange;
  config.bitwidth = ADC_BITWIDTH_DEFAULT;
  for (int attempt = 0; attempt < 2; ++attempt) {
    if (adc_oneshot_config_channel(unit, channel, &config) == ESP_OK) {
      return true;
    }
  }
  return false;
}

std::optional<int> ReadAnalogPin(adc_channel_t channel) noexcept {
  if (unit == nullptr) {
    return std::nullopt;
  }
  int reading = 0;
  const MutexLock lock(mutex);
  if (adc_oneshot_read(unit, channel, &reading) != ESP_OK) {
    return std::nullopt;
  }
  return reading;
}

bool VoltagePin::Start() noexcept {
  if (!StartAnalogPin(channel_)) {
    return false;
  }
  if (calibration_ == nullptr) {
    adc_cali_curve_fitting_config_t config = {};
    config.unit_id = ADC_UNIT_1;
    config.chan = channel_;
    config.atten = kWidestRange;
    config.bitwidth = ADC_BITWIDTH_DEFAULT;
    if (adc_cali_create_scheme_curve_fitting(&config, &calibration_) != ESP_OK) {
      calibration_ = nullptr;
    }
  }
  return true;
}

std::optional<int> VoltagePin::Millivolts() noexcept {
  const std::optional<int> reading = ReadAnalogPin(channel_);
  if (!reading) {
    return std::nullopt;
  }
  int millivolts = 0;
  if (calibration_ == nullptr || adc_cali_raw_to_voltage(calibration_, *reading, &millivolts) != ESP_OK) {
    millivolts = (*reading * fullScaleMv_) / kHighestReading;
  }
  return millivolts;
}

core::BatteryReading VoltagePin::MeasureBattery(int dividerThousandths) noexcept {
  std::int32_t sum = 0;
  int least = INT_MAX;
  int most = INT_MIN;
  int taken = 0;
  for (int i = 0; i < kBatteryReadings; ++i) {
    const std::optional<int> atPin = Millivolts();
    if (!atPin) {
      continue;
    }
    const int battery = (*atPin * dividerThousandths) / 1000;
    sum += battery;
    least = std::min(least, battery);
    most = std::max(most, battery);
    ++taken;
  }
  if (taken == 0) {
    return {};
  }
  return {.ok = true,
          .calibrated = calibration_ != nullptr,
          .millivolts = static_cast<std::uint16_t>(sum / taken),
          .least = static_cast<std::uint16_t>(least),
          .most = static_cast<std::uint16_t>(most)};
}

}  // namespace bn::hw
