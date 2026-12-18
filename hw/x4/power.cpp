#include "xteink/power.h"

#include <driver/gpio.h>
#include <esp_adc/adc_cali.h>
#include <esp_adc/adc_cali_scheme.h>
#include <esp_adc/adc_oneshot.h>
#include <esp_err.h>
#include <esp_pm.h>
#include <esp_sleep.h>
#include <esp_system.h>
#include <esp_task_wdt.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <sdkconfig.h>

#include <algorithm>
#include <atomic>
#include <climits>
#include <cstdint>
#include <utility>

#include "core/input.h"
#include "esp32/loop.h"
#include "xteink/adc.h"

// The Xteink X4's power.
//
// The battery's voltage reaches an analog pin, halved by two resistors. One
// pin reports whether USB power is present, and another holds the battery's
// power on: a switch in the battery's line stays closed as long as that pin
// is high, and the port switches the device off by pulling the pin low.
// Without USB power the chip then has no power at all, and the Power button
// starts it again through its own wiring. That is also how the X4 sleeps
// (Sleep()), and at a start from power-off the firmware switches the device
// off again unless Power is still held (X4ConfirmPowerOn()).
//
// The battery's pin and its divider follow the OpenX4 community SDK, and
// the other two pins, with the method of switching off, follow CrossPoint
// (see THIRD_PARTY.md for both).

namespace bn::hw {

namespace {

constexpr adc_channel_t kBattery = ADC_CHANNEL_0;   // GPIO 0: half the battery's voltage.
constexpr gpio_num_t kPinUsbPower = GPIO_NUM_20;    // High while USB power is present.
constexpr gpio_num_t kPinPowerHold = GPIO_NUM_13;   // High keeps the battery's power on.
constexpr gpio_num_t kPinPowerButton = GPIO_NUM_3;  // Low while the button is down.

// The number of readings averaged into one voltage.
constexpr int kReadings = 64;
// The voltage that the converter's full reading represents where the chip
// has no calibration of its own to apply: its nominal range at this
// setting.
constexpr int kNominalFullScaleMv = 2500;
constexpr int kFullReading = 4095;

// The chip's clock: at its fastest, and at its slowest with the main
// crystal still its source.
constexpr int kFullSpeedMhz = 160;
constexpr int kLowSpeedMhz = 10;

// How long the card gets to finish its last command before the power
// goes.
constexpr TickType_t kBeforeOff = pdMS_TO_TICKS(200);

// How often Sleep() looks at the Power button while it waits awake on USB
// power.
constexpr TickType_t kButtonLookTicks = pdMS_TO_TICKS(20);

class X4PowerPort final : public core::Power {
 public:
  [[nodiscard]] bool Start() noexcept override {
    if (ready_) {
      return true;
    }
    // The USB pin and sleep callbacks are independent of the converter.
    if (!started_) {
      started_ = true;
      // An input with neither of the chip's pulls. The pin is the chip's
      // serial receive line, and the chip starts with its pull-up enabled on
      // it. The board pulls the pin low by itself when there is no USB power,
      // and with the pull-up working against that, the pin rests partway to
      // its threshold. While the panel's supply is on, the pin then reads high
      // for a fraction of a microsecond thousands of times a second. With the
      // pull-up disabled it does not.
      gpio_set_direction(kPinUsbPower, GPIO_MODE_INPUT);
      gpio_set_pull_mode(kPinUsbPower, GPIO_FLOATING);

#if CONFIG_PM_LIGHT_SLEEP_CALLBACKS
      esp_pm_sleep_cbs_register_config_t callbacks = {};
      callbacks.enter_cb = &OnSleep;
      callbacks.exit_cb = &OnWake;
      callbacks.exit_cb_user_arg = this;
      (void)esp_pm_light_sleep_register_cbs(&callbacks);
#endif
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
#if CONFIG_PM_ENABLE
    esp_pm_config_t config = {};
    config.max_freq_mhz = kFullSpeedMhz;
    config.min_freq_mhz = mode == core::PowerMode::kLowClock ? kLowSpeedMhz : kFullSpeedMhz;
    config.light_sleep_enable = mode == core::PowerMode::kLightSleep;
    if (config.light_sleep_enable) {
      // The pin that keeps the battery's power on must stay unchanged
      // while the chip sleeps, when other pins are switched off
      // (esp32/loop.h): without this the device would switch itself off
      // at its first sleep. That is all it needs, because this chip keeps
      // its pins powered in light sleep. A pad hold would do more than
      // that: it would survive a restart and keep the pin from the next
      // firmware.
      KeepPinThroughSleep(kPinPowerHold);
    }
    return esp_pm_configure(&config) == ESP_OK;
#else
    // This firmware supports only staying awake at full speed.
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
      // The buttons' timer reads the same converter from its own task, and
      // the converter rejects a reading while it is in use. So this code
      // takes its reading while no other task can run: a rejected reading
      // of the buttons would look like a released button.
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

  // The X4 has no gauge: the port measures its battery on an analog pin,
  // which reveals nothing about the current.
  [[nodiscard]] core::BatteryCurrent Current() noexcept override { return {}; }

  [[nodiscard]] bool ExternalPower() noexcept override { return gpio_get_level(kPinUsbPower) != 0; }

  [[nodiscard]] bool ConfirmOnBattery() noexcept override { return !ExternalPower(); }

  // The firmware reads no charging status on the X4, which has no gauge.
  [[nodiscard]] bool ChargeDone() noexcept override { return false; }
  [[nodiscard]] const core::BatteryModel* Model() noexcept override { return nullptr; }
  [[nodiscard]] std::uint16_t SwitchOffUnderMv() noexcept override { return 0; }

  [[nodiscard]] core::SleepStats Sleeping() noexcept override {
    return {.asleepUs = asleepUs_.load(std::memory_order_relaxed), .sleeps = sleeps_.load(std::memory_order_relaxed)};
  }

  // The X4 sleeps by switching off (SwitchOff()): on its battery it then
  // draws nothing, and the Power button starts it again, which is how it
  // wakes (core/power.h).
  bool CanSleep() noexcept override { return true; }

  // On USB power the chip stays awake, so that a computer can still reach
  // it, and the port looks at the Power button every kButtonLookTicks: the
  // button held for core::kHoldUs restarts the chip, as it starts the device
  // from off on its battery (X4ConfirmPowerOn()). If USB power goes
  // meanwhile, the port switches the device off. On its battery, the port
  // switches it off at once.
  void Sleep() noexcept override {
    // This call does not return, so the loop's task leaves the watchdog.
    (void)esp_task_wdt_delete(nullptr);
    // The press that asked for sleep ends first.
    while (gpio_get_level(kPinPowerButton) == 0) {
      vTaskDelay(kButtonLookTicks);
    }
    std::int64_t downSince = -1;
    while (ExternalPower()) {
      const std::int64_t now = esp_timer_get_time();
      if (gpio_get_level(kPinPowerButton) != 0) {
        downSince = -1;
      } else if (downSince < 0) {
        downSince = now;
      } else if (static_cast<std::uint64_t>(now - downSince) >= core::kHoldUs) {
        esp_restart();
      }
      vTaskDelay(kButtonLookTicks);
    }
    SwitchOff();
  }

  void SwitchOff() noexcept override {
    vTaskDelay(kBeforeOff);
    // Release the battery, and hold the pin at that level through what
    // follows. (A hold left on the pin by an earlier switch-off, which a
    // restart on USB power does not clear, would keep it from moving.)
    gpio_hold_dis(kPinPowerHold);
    gpio_set_direction(kPinPowerHold, GPIO_MODE_OUTPUT);
    gpio_set_level(kPinPowerHold, 0);
    gpio_hold_en(kPinPowerHold);
    gpio_deep_sleep_hold_en();
    // While USB power is present the chip still has power, and this is only
    // its deepest sleep, which the Power button ends. Either way, the
    // firmware next starts from the beginning.
    (void)esp_sleep_enable_gpio_wakeup_on_hp_periph_powerdown(1ULL << unsigned{std::to_underlying(kPinPowerButton)},
                                                              ESP_GPIO_WAKEUP_GPIO_LOW);
    esp_deep_sleep_start();
  }

 private:
#if CONFIG_PM_LIGHT_SLEEP_CALLBACKS
  // Runs in the idle task on the way into each light sleep. The mark that a
  // reset keeps then records the chip as asleep until OnWake() clears it,
  // so a reset that comes in between is known to have come during a sleep.
  static esp_err_t OnSleep(std::int64_t /*expectedUs*/, void* /*unused*/) noexcept {
    MarkLightSleep(true);
    return ESP_OK;
  }

  // Runs in the idle task each time the chip has completed its sleep
  // sequence, with how long it slept. Nothing here may wait.
  static esp_err_t OnWake(std::int64_t sleptUs, void* self) noexcept {
    MarkLightSleep(false);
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

void X4ConfirmPowerOn() noexcept {
  if (esp_reset_reason() != ESP_RST_POWERON) {
    return;
  }
  // Read as the port reads them: USB power without the chip's pull-up, which
  // works against the board's pull-down, and the button with it.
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
  // The port reads the button at least once, however long the start took,
  // and each time only after a wait, which also gives the pull-up time to
  // raise the pin of a button that is up.
  do {
    vTaskDelay(kButtonLookTicks);
    if (gpio_get_level(kPinPowerButton) != 0) {
      X4Power().SwitchOff();
    }
  } while (static_cast<std::uint64_t>(esp_timer_get_time()) < core::kHoldUs);
}

core::Power& X4Power() noexcept {
  static X4PowerPort instance;
  return instance;
}

}  // namespace bn::hw
