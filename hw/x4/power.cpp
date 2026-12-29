#include "xteink/power.h"

#include <driver/gpio.h>
#include <esp_adc/adc_cali.h>
#include <esp_adc/adc_cali_scheme.h>
#include <esp_adc/adc_oneshot.h>
#include <esp_err.h>
#include <esp_pm.h>
#include <esp_private/esp_clk.h>
#include <esp_sleep.h>
#include <esp_system.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <sdkconfig.h>
#include <soc/rtc.h>

#include <algorithm>
#include <climits>
#include <cstdint>
#include <utility>

#include "core/input.h"
#include "device_power.h"
#include "esp32/light_sleep.h"
#include "esp32/loop.h"
#include "esp32/usb_wait.h"
#include "hw/power_on_hold.h"
#include "xteink/adc.h"

// The Xteink X4's power.
//
// The battery's voltage reaches an analog pin, halved by two resistors. One
// pin reports whether USB power is present, and another holds the battery's
// power on: a switch in the battery's line stays closed as long as that pin
// is high, and the port switches the device off by pulling the pin low.
// Without USB power the chip then has no power at all, and the Power button
// starts it again through its own wiring. That is also how the X4 sleeps
// (Sleep()), and after a start from power-off the firmware switches the device
// off again unless Power stays down long enough (X4WatchPowerOn()).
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

// An estimate, not a measurement of a whole discharge
// (docs/battery-calibration.md). From 60% to 90%, the voltages are those of an
// X4 that ran for 12.8 hours at a steady load, from 4,060 to 3,823 mV, if it
// began with 97% of its charge and used 3.3% an hour, or 21 mA. A full X4
// read 4,110 mV. Below 60% they follow a published curve (THIRD_PARTY.md,
// FreeInk, for the batteries). The capacity is 97% of the rated 650 mAh.
constexpr core::BatteryModel kX4Battery = {
    .capacityMah = 630,
    .millivoltsAtTenths = {3400, 3645, 3720, 3755, 3775, 3805, 3855, 3920, 3985, 4025, 4110},
};

// How often X4ConfirmPowerOn() looks at the Power button while it waits.
constexpr TickType_t kButtonLookTicks = pdMS_TO_TICKS(10);

// The press that switched the device on (X4WatchPowerOn()).
constinit PowerOnHold pressAtStart;

class X4PowerPort final : public DevicePower {
 public:
  [[nodiscard]] bool Start() noexcept override {
    if (ready_) {
      return true;
    }
    // The USB pin and the count of light sleeps are independent of the
    // converter.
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
    if (!ready_) {
      return result;
    }
    reading_.Hold();
    std::int32_t sum = 0;
    int least = INT_MAX;
    int most = INT_MIN;
    int taken = 0;
    for (int i = 0; i < kReadings; ++i) {
      // The buttons' timer reads the same converter from its own task. The
      // converter's lock is free between these readings, so the timer waits
      // for one of them at the most.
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

  // The X4 has no gauge: the port measures its battery on an analog pin,
  // which reveals nothing about the current.
  [[nodiscard]] core::BatteryCurrent Current() noexcept override { return {}; }

  [[nodiscard]] bool ExternalPower() noexcept override { return gpio_get_level(kPinUsbPower) != 0; }

  [[nodiscard]] bool ConfirmOnBattery() noexcept override { return !ExternalPower(); }

  // The firmware reads no charging status on the X4, which has no gauge.
  [[nodiscard]] bool ChargeDone() noexcept override { return false; }
  [[nodiscard]] const core::BatteryModel* Model() noexcept override { return &kX4Battery; }
  [[nodiscard]] std::uint16_t SwitchOffUnderMv() noexcept override { return 0; }

  [[nodiscard]] core::SleepStats Sleeping() noexcept override { return sleeps_.Stats(); }

  // The X4 sleeps by switching off (SwitchOff()): on its battery it then
  // draws nothing, and the Power button starts it again, which is how it
  // wakes (core/power.h).
  bool CanSleep() noexcept override { return true; }

  // On USB power the chip stays awake, so that a computer can still reach
  // it, and the Power button, held for core::kHoldUs, restarts the chip
  // (esp32/usb_wait.h), as it starts the device from off on its battery
  // (X4WatchPowerOn()). If USB power goes meanwhile, the port switches the
  // device off. On its battery, the port switches it off at once.
  void Sleep() noexcept override {
    StayAwakeOnUsbPower(*this, kPinPowerButton, 0);
    SwitchOff();
  }

  void SwitchOff() noexcept override {
    vTaskDelay(kBeforeOff);
    // Release the battery, and hold the pin at that level through what
    // follows. (X4ReleaseHoldPin() has released a hold that an earlier
    // switch-off left on the pin. A hold would keep it from moving.)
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
  adc_cali_handle_t calibration_ = nullptr;
  AwakeHold reading_{"battery"};
  LightSleepCount sleeps_;
  bool started_ = false;
  bool ready_ = false;
};

}  // namespace

void X4ReleaseHoldPin() noexcept { (void)gpio_hold_dis(kPinPowerHold); }

void X4WatchPowerOn() noexcept {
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
  // ESP-IDF's timer starts with the firmware, after the bootloader has loaded
  // it. The RTC's counter starts with the chip. esp_rtc_get_time_us() would not
  // do: it leaves out the time before ESP-IDF measured the counter's rate.
  const std::uint64_t chipRanUs = rtc_time_slowclk_to_us(rtc_time_get(), esp_clk_slowclk_cal_get());
  pressAtStart.Begin(static_cast<std::uint64_t>(esp_timer_get_time()), chipRanUs);
}

void X4SeePowerButton(bool down, std::uint64_t nowUs) noexcept { (void)pressAtStart.Look(down, nowUs); }

void X4ConfirmPowerOn() noexcept {
  using Press = PowerOnHold::Press;
  // The buttons' timer looks as well, every few milliseconds, and sees a
  // button that comes up while the application prepares the first page. The
  // looks here settle the press where that timer could not be started.
  const auto look = [] {
    return pressAtStart.Look(gpio_get_level(kPinPowerButton) == 0, static_cast<std::uint64_t>(esp_timer_get_time()));
  };
  Press press = look();
  while (press == Press::kWaiting) {
    vTaskDelay(kButtonLookTicks);
    press = look();
  }
  if (press == Press::kReleased) {
    X4Power().SwitchOff();
  }
}

core::Power& X4Power() noexcept {
  static X4PowerPort instance;
  return instance;
}

}  // namespace bn::hw
