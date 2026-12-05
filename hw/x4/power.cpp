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
#include <sdkconfig.h>

#include <algorithm>
#include <atomic>
#include <climits>
#include <cstdint>
#include <utility>

#include "esp32/loop.h"
#include "xteink/adc.h"

// The Xteink X4's power.
//
// The battery's voltage is on an analogue pin, halved by two resistors.
// One pin says whether USB power is there, and one holds the battery's
// power on: a switch in the battery's line stays closed for as long as
// that pin is high, and pulling it low is how the device is switched off.
// With no USB power the chip then has no power at all, and the Power
// button starts it again by its own wiring.
//
// The battery's pin and its divider follow the OpenX4 community SDK, and
// the other two pins, with the way of switching off, follow CrossPoint
// (see THIRD_PARTY.md for both).

namespace bn::hw {

namespace {

constexpr adc_channel_t kBattery = ADC_CHANNEL_0;   // GPIO 0: half the battery's voltage.
constexpr gpio_num_t kPinUsbPower = GPIO_NUM_20;    // High while USB power is there.
constexpr gpio_num_t kPinPowerHold = GPIO_NUM_13;   // High keeps the battery's power on.
constexpr gpio_num_t kPinPowerButton = GPIO_NUM_3;  // Low while the button is down.

// Readings that go into one voltage.
constexpr int kReadings = 64;
// What the converter's full reading stands for where the chip has no
// calibration of its own to apply: its nominal range at this setting.
constexpr int kNominalFullScaleMv = 2500;
constexpr int kFullReading = 4095;

// The chip's clock: at its fastest, and at its slowest with the main
// crystal still its source.
constexpr int kFullSpeedMhz = 160;
constexpr int kLowSpeedMhz = 10;

// How long the card is given to finish what it was last told, before the
// power goes.
constexpr TickType_t kBeforeOff = pdMS_TO_TICKS(200);

class X4PowerPort final : public core::Power {
 public:
  [[nodiscard]] bool Start() noexcept override {
    if (started_) {
      return ready_;
    }
    started_ = true;
    // An input with neither of the chip's pulls. The pin is the chip's
    // serial receive line, and the chip starts with its pull-up on it. The
    // board pulls the pin low by itself when there is no USB power, and
    // with the pull-up against that the pin rests part of the way to its
    // threshold: while the panel's supply is on it then reads high for a
    // fraction of a microsecond thousands of times a second. With the
    // pull-up off it does not.
    gpio_set_direction(kPinUsbPower, GPIO_MODE_INPUT);
    gpio_set_pull_mode(kPinUsbPower, GPIO_FLOATING);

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
#if CONFIG_PM_LIGHT_SLEEP_CALLBACKS
    esp_pm_sleep_cbs_register_config_t callbacks = {};
    callbacks.exit_cb = &OnWake;
    callbacks.exit_cb_user_arg = this;
    (void)esp_pm_light_sleep_register_cbs(&callbacks);
#endif
    return ready_;
  }

  [[nodiscard]] bool SetMode(core::PowerMode mode) noexcept override {
#if CONFIG_PM_ENABLE
    esp_pm_config_t config = {};
    config.max_freq_mhz = kFullSpeedMhz;
    config.min_freq_mhz = mode == core::PowerMode::kLowClock ? kLowSpeedMhz : kFullSpeedMhz;
    config.light_sleep_enable = mode == core::PowerMode::kLightSleep;
    if (config.light_sleep_enable) {
      // The pin that keeps the battery's power on is to stay as it is
      // while the chip sleeps, where other pins are switched off
      // (esp32/loop.h): without this the device would switch itself off
      // at its first sleep. That is all it needs: this chip keeps its
      // pins powered in light sleep. A pad hold would do more than that,
      // and outlive a restart, keeping the pin from the next firmware.
      KeepPinThroughSleep(kPinPowerHold);
    }
    return esp_pm_configure(&config) == ESP_OK;
#else
    // Awake and at full speed is all this firmware does.
    return mode == core::PowerMode::kAwake;
#endif
  }

  [[nodiscard]] core::BatteryReading Battery() noexcept override {
    core::BatteryReading result;
    adc_oneshot_unit_handle_t adc = XteinkAdc();
    if (!ready_ || adc == nullptr) {
      return result;
    }
    reading_.Hold();
    std::int32_t sum = 0;
    int least = INT_MAX;
    int most = INT_MIN;
    int taken = 0;
    for (int i = 0; i < kReadings; ++i) {
      // The buttons' timer reads the same converter from a task of its
      // own, and a reading that finds the converter in use is refused. So
      // this one is made where no other task can come in: a refused
      // reading of the buttons would look like a button let go.
      int raw = 0;
      vTaskSuspendAll();
      const esp_err_t read = adc_oneshot_read(adc, kBattery, &raw);
      (void)xTaskResumeAll();
      if (read != ESP_OK) {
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

  // The X4 has no gauge: its battery is measured on an analogue pin, which
  // says nothing of the current.
  [[nodiscard]] core::BatteryCurrent Current() noexcept override { return {}; }

  [[nodiscard]] bool ExternalPower() noexcept override { return gpio_get_level(kPinUsbPower) != 0; }

  [[nodiscard]] core::SleepStats Sleeping() noexcept override {
    return {.asleepUs = asleepUs_.load(std::memory_order_relaxed), .sleeps = sleeps_.load(std::memory_order_relaxed)};
  }

  // The X4 is not put to sleep by its Power button yet. The chip can sleep,
  // but which of the device's pins can wake it, and what of it has to be
  // switched off first for it to draw little, have not been found out.
  bool CanSleep() noexcept override { return false; }
  void Sleep() noexcept override {}

  void SwitchOff() noexcept override {
    vTaskDelay(kBeforeOff);
    // Let go of the battery, and keep the pin there through what follows.
    // (A hold left on it by an earlier switching off, which a restart on
    // USB power does not clear, would keep it from moving.)
    gpio_hold_dis(kPinPowerHold);
    gpio_set_direction(kPinPowerHold, GPIO_MODE_OUTPUT);
    gpio_set_level(kPinPowerHold, 0);
    gpio_hold_en(kPinPowerHold);
    gpio_deep_sleep_hold_en();
    // With USB power there the chip is still fed, and this is only its
    // deepest sleep, which the Power button ends. Either way what runs
    // next is a start from the beginning.
    (void)esp_sleep_enable_gpio_wakeup_on_hp_periph_powerdown(1ULL << unsigned{std::to_underlying(kPinPowerButton)},
                                                              ESP_GPIO_WAKEUP_GPIO_LOW);
    esp_deep_sleep_start();
  }

 private:
#if CONFIG_PM_LIGHT_SLEEP_CALLBACKS
  // In the idle task, each time the chip has been through its going to
  // sleep, with how long it was away. Nothing here may wait.
  static esp_err_t OnWake(std::int64_t sleptUs, void* self) noexcept {
    auto* power = static_cast<X4PowerPort*>(self);
    if (sleptUs > 0) {
      power->asleepUs_.fetch_add(static_cast<std::uint64_t>(sleptUs), std::memory_order_relaxed);
      power->sleeps_.fetch_add(1, std::memory_order_relaxed);
    }
    return ESP_OK;
  }
#endif

  adc_cali_handle_t calibration_ = nullptr;
  AwakeHold reading_{"battery"};
  std::atomic<std::uint64_t> asleepUs_{0};
  std::atomic<std::uint32_t> sleeps_{0};
  bool started_ = false;
  bool ready_ = false;
};

}  // namespace

core::Power& X4Power() noexcept {
  static X4PowerPort instance;
  return instance;
}

}  // namespace bn::hw
