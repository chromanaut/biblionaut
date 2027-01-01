#include "xteink/power.h"

#include <driver/gpio.h>
#include <esp_adc/adc_cali.h>
#include <esp_adc/adc_cali_scheme.h>
#include <esp_adc/adc_oneshot.h>
#include <esp_err.h>
#include <esp_pm.h>
#include <esp_sleep.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <algorithm>
#include <climits>
#include <cstdint>
#include <utility>

#include "device_power.h"
#include "esp32/light_sleep.h"
#include "esp32/loop.h"
#include "esp32/start_press.h"
#include "esp32/usb_wait.h"
#include "xteink/adc.h"

// The Xteink X4's power port (docs/power.md, The battery, and switching off).
//
// The battery's pin and its divider come from the OpenX4 community SDK. The
// other pins and the method of switching off come from CrossPoint
// (THIRD_PARTY.md).

namespace bn::hw {

namespace {

constexpr adc_channel_t kBattery = ADC_CHANNEL_0;   // GPIO 0: half the battery's voltage.
constexpr gpio_num_t kPinUsbPower = GPIO_NUM_20;    // High while USB power is present.
constexpr gpio_num_t kPinPowerHold = GPIO_NUM_13;   // High keeps the battery's power on.
constexpr gpio_num_t kPinPowerButton = GPIO_NUM_3;  // Low while the button is down.

// The number of readings averaged into one voltage.
constexpr int kReadings = 64;
// The voltage of the converter's full reading, if the chip has no calibration:
// the nominal range at this attenuation.
constexpr int kNominalFullScaleMv = 2500;
constexpr int kFullReading = 4095;

// The fastest clock of the chip, and the slowest that still comes from the main
// crystal.
constexpr int kFullSpeedMhz = 160;
constexpr int kLowSpeedMhz = 10;

// The time for the card to finish its last command before the power goes off.
constexpr TickType_t kBeforeOff = pdMS_TO_TICKS(200);

// An estimate (docs/battery-calibration.md, Where the estimates come from). The
// capacity is 97% of the rated 650 mAh.
constexpr core::BatteryModel kX4Battery = {
    .capacityMah = 630,
    .millivoltsAtTenths = {3400, 3645, 3720, 3755, 3775, 3805, 3855, 3920, 3985, 4025, 4110},
};

constinit StartPress startPress{kPinPowerButton, 0};

class X4PowerPort final : public DevicePower {
 public:
  [[nodiscard]] bool Start() noexcept override {
    if (ready_) {
      return true;
    }
    // The USB pin and the count of light sleeps work without the converter, so
    // set them up even if it fails.
    if (!started_) {
      started_ = true;
      // The pin is the chip's serial receive line, so the chip starts with its
      // pull-up on. Switch the pull-up off, because it works against the
      // board's pull-down. With the pull-up on and no USB power, the pin reads
      // high for an instant, thousands of times a second, while the panel's
      // supply is on.
      gpio_set_direction(kPinUsbPower, GPIO_MODE_INPUT);
      gpio_set_pull_mode(kPinUsbPower, GPIO_FLOATING);
      sleeps_.Start();
    }
    ready_ = XteinkAdcUse(kBattery);
    if (ready_) {
      adc_cali_curve_fitting_config_t calibration = {};
      calibration.unit_id = ADC_UNIT_1;
      calibration.chan = kBattery;
      calibration.atten = ADC_ATTEN_DB_12;
      calibration.bitwidth = ADC_BITWIDTH_DEFAULT;
      if (adc_cali_create_scheme_curve_fitting(&calibration, &calibration_) != ESP_OK) {
        calibration_ = nullptr;
      }
    }
    return ready_;
  }

  [[nodiscard]] bool SetMode(core::PowerMode mode) noexcept override {
    esp_pm_config_t config = {};
    config.max_freq_mhz = kFullSpeedMhz;
    config.min_freq_mhz = mode == core::PowerMode::kLowClock ? kLowSpeedMhz : kFullSpeedMhz;
    config.light_sleep_enable = mode == core::PowerMode::kLightSleep;
    if (config.light_sleep_enable) {
      // Without this, the device would switch itself off at its first light
      // sleep. A hold is not necessary, because this chip keeps its pins
      // powered in light sleep. It would also outlast a restart, and keep the
      // next firmware from changing the pin.
      KeepPinThroughSleep(kPinPowerHold);
    }
    return esp_pm_configure(&config) == ESP_OK;
  }

  [[nodiscard]] core::BatteryReading Battery() noexcept override {
    core::BatteryReading result;
    if (!ready_) {
      return result;
    }
    reading_.Hold();
    std::int32_t sum = 0;
    int least = INT_MAX;
    int most = INT_MIN;
    int taken = 0;
    for (int i = 0; i < kReadings; ++i) {
      // The buttons' timer reads the same converter from its own task. Each
      // call holds the converter's lock for one reading, so the timer waits for
      // at most one.
      int raw = 0;
      if (!XteinkAdcRead(kBattery, raw)) {
        continue;
      }
      int atPin = 0;
      if (calibration_ == nullptr || adc_cali_raw_to_voltage(calibration_, raw, &atPin) != ESP_OK) {
        atPin = (raw * kNominalFullScaleMv) / kFullReading;
      }
      const int battery = atPin * 2;  // The divider halves it.
      sum += battery;
      least = std::min(least, battery);
      most = std::max(most, battery);
      ++taken;
    }
    reading_.Release();
    if (taken == 0) {
      return result;
    }
    result.ok = true;
    result.calibrated = calibration_ != nullptr;
    result.millivolts = static_cast<std::uint16_t>(sum / taken);
    result.least = static_cast<std::uint16_t>(least);
    result.most = static_cast<std::uint16_t>(most);
    return result;
  }

  // The X4 has no gauge, so it cannot measure the current.
  [[nodiscard]] core::BatteryCurrent Current() noexcept override { return {}; }

  [[nodiscard]] bool ExternalPower() noexcept override { return gpio_get_level(kPinUsbPower) != 0; }

  [[nodiscard]] bool ConfirmOnBattery() noexcept override { return !ExternalPower(); }

  // The firmware cannot tell when an X4's charge is done.
  [[nodiscard]] bool ChargeDone() noexcept override { return false; }
  [[nodiscard]] const core::BatteryModel* Model() noexcept override { return &kX4Battery; }
  // The application does not switch an X4 off when the battery is low, because
  // the voltage of its empty battery has not been measured
  // (docs/battery-calibration.md, The full discharge).
  [[nodiscard]] std::uint16_t SwitchOffUnderMv() noexcept override { return 0; }

  [[nodiscard]] core::SleepStats Sleeping() noexcept override { return sleeps_.Stats(); }

  bool CanSleep() noexcept override { return true; }

  // Switches the device off. On USB power, it first waits, awake, until USB
  // power ends, so that a computer can still reach the chip. Meanwhile, holding
  // Power restarts the chip (esp32/usb_wait.h).
  void Sleep() noexcept override {
    StayAwakeOnUsbPower(*this, kPinPowerButton, 0);
    SwitchOff();
  }

  void SwitchOff() noexcept override {
    vTaskDelay(kBeforeOff);
    // Disconnect the battery, and hold the pin low through deep sleep. An
    // earlier hold would keep the pin from changing.
    gpio_hold_dis(kPinPowerHold);
    gpio_set_direction(kPinPowerHold, GPIO_MODE_OUTPUT);
    gpio_set_level(kPinPowerHold, 0);
    gpio_hold_en(kPinPowerHold);
    gpio_deep_sleep_hold_en();
    // If USB power is present, the chip still has power and enters deep sleep,
    // which the Power button ends. The firmware then starts from the beginning.
    (void)esp_sleep_enable_gpio_wakeup_on_hp_periph_powerdown(1ULL << unsigned{std::to_underlying(kPinPowerButton)},
                                                              ESP_GPIO_WAKEUP_GPIO_LOW);
    esp_deep_sleep_start();
  }

 private:
  adc_cali_handle_t calibration_ = nullptr;
  AwakeHold reading_{"battery"};
  LightSleepCount sleeps_;
  bool started_ = false;
  bool ready_ = false;
};

}  // namespace

void X4ReleaseHoldPin() noexcept { (void)gpio_hold_dis(kPinPowerHold); }

void X4WatchPowerOn() noexcept {
  // The USB pin has no pull-up, because it would work against the board's
  // pull-down (X4PowerPort::Start()). The button needs the chip's pull-up.
  gpio_config_t usb = {};
  usb.pin_bit_mask = 1ULL << unsigned{std::to_underlying(kPinUsbPower)};
  usb.mode = GPIO_MODE_INPUT;
  (void)gpio_config(&usb);
  if (gpio_get_level(kPinUsbPower) != 0) {
    return;
  }
  gpio_config_t button = {};
  button.pin_bit_mask = 1ULL << unsigned{std::to_underlying(kPinPowerButton)};
  button.mode = GPIO_MODE_INPUT;
  button.pull_up_en = GPIO_PULLUP_ENABLE;
  (void)gpio_config(&button);
  startPress.Watch();
}

StartPress& X4StartPress() noexcept { return startPress; }

core::Power& X4Power() noexcept {
  static X4PowerPort instance;
  return instance;
}

}  // namespace bn::hw
