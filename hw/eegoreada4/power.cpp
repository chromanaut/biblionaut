#include "eegoreada4/power.h"

#include <driver/gpio.h>
#include <driver/usb_serial_jtag.h>
#include <esp_adc/adc_cali.h>
#include <esp_adc/adc_cali_scheme.h>
#include <esp_adc/adc_oneshot.h>
#include <esp_err.h>
#include <esp_sleep.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <algorithm>
#include <climits>
#include <cstdint>
#include <optional>

#include "core/power.h"
#include "device_power.h"
#include "eegoreada4/board.h"
#include "eegoreada4/cw2015.h"
#include "eegoreada4/light.h"
#include "eegoreada4/touch.h"
#include "esp32/light_sleep.h"
#include "esp32/loop.h"
#include "esp32/start_press.h"
#include "esp32/usb_wait.h"
#include "hw/charge_end.h"

// The power of the Eegoread A4 and A4 Lite.
//
// A CW2015 gauge measures the battery's voltage and works out the percentage
// of its charge that is left, from a profile of the battery that the maker's
// firmware gave it. It measures no current, so the port reports none.
//
// An older unit has no gauge. Its battery's voltage reaches GPIO10 through a
// divider while GPIO6 is high, as board detection leaves it on such a unit
// (eegoreada4/board.cpp). The pin and the divider follow FreeInk's SDK, which
// reports a unit that read 4,120 to 4,080 mV that way (THIRD_PARTY.md). This
// firmware has not run on an older unit.
//
// No pin is known that shows whether USB power is present. The charger holds
// GPIO11 high while it charges, and the chip's USB unit can tell whether a
// computer is at the other end of the cable, so the port counts either as USB
// power. With a full battery on a wall charger it therefore reports none.
// While a computer is connected and the charger does not charge, a battery
// that reads close to the 4.2 V it is charged to is full (hw/charge_end.h).
//
// GPIO4 keeps the board's power on while it is high. The port switches the
// device off by pulling the pin low, as the maker's firmware does when the
// battery is empty, and the Power key starts it again through the board's own
// wiring. That is also how the device sleeps (Sleep()), as the X4 does. After a
// start from power-off, the firmware switches the device off again unless the
// key stays down long enough (EegoreadA4StartPress()).
//
// Between turns of the application's loop the chip can sleep lightly, once
// the application asks for it (SetMode()), with the front light on or off:
// the light's driver keeps it on by itself. While the chip is awake, its clock
// stays at full speed.

namespace bn::hw {

namespace {

constexpr int kFullSpeedMhz = 240;

// How long the card gets to finish its last command before the power goes.
constexpr TickType_t kBeforeOff = pdMS_TO_TICKS(200);

// An estimate, not a measurement (docs/battery-calibration.md): the PaperS3's
// table, and 97% of the rated 2,000 mAh. The level comes from the gauge's
// percentage, so only an older unit uses the table.
constexpr core::BatteryModel kEegoreadA4Battery = {
    .capacityMah = 1950,
    .millivoltsAtTenths = {3400, 3645, 3720, 3755, 3775, 3805, 3855, 3905, 3965, 4045, 4130},
};
// The least that the full battery reads while USB power runs the device.
constexpr std::uint16_t kFullMv = 4050;
// The power check asks whether the charge is done at every turn of the loop,
// but the port measures only this often.
constexpr std::uint64_t kLookAtChargeEveryUs = 1'000'000;

// The battery of an older unit, on an analog pin.
class BatteryPin {
 public:
  [[nodiscard]] bool Start() noexcept {
    if (adc_ == nullptr) {
      adc_oneshot_unit_init_cfg_t unit = {};
      unit.unit_id = ADC_UNIT_1;
      if (adc_oneshot_new_unit(&unit, &adc_) != ESP_OK) {
        adc_ = nullptr;
        return false;
      }
    }
    adc_oneshot_chan_cfg_t channel = {};
    channel.atten = ADC_ATTEN_DB_12;
    channel.bitwidth = ADC_BITWIDTH_DEFAULT;
    if (adc_oneshot_config_channel(adc_, kChannel, &channel) != ESP_OK) {
      return false;
    }
    adc_cali_curve_fitting_config_t calibration = {};
    calibration.unit_id = ADC_UNIT_1;
    calibration.chan = kChannel;
    calibration.atten = ADC_ATTEN_DB_12;
    calibration.bitwidth = ADC_BITWIDTH_DEFAULT;
    if (calibration_ == nullptr && adc_cali_create_scheme_curve_fitting(&calibration, &calibration_) != ESP_OK) {
      calibration_ = nullptr;
    }
    started_ = true;
    return true;
  }

  [[nodiscard]] core::BatteryReading Read() noexcept {
    core::BatteryReading result;
    std::int32_t sum = 0;
    int least = INT_MAX;
    int most = INT_MIN;
    int taken = 0;
    for (int i = 0; started_ && i < kReadings; ++i) {
      int raw = 0;
      if (adc_oneshot_read(adc_, kChannel, &raw) != ESP_OK) {
        continue;
      }
      int atPin = 0;
      if (calibration_ == nullptr || adc_cali_raw_to_voltage(calibration_, raw, &atPin) != ESP_OK) {
        atPin = (raw * kNominalFullScaleMv) / kFullReading;
      }
      const int battery = (atPin * kDividerThousandths) / 1000;
      sum += battery;
      least = std::min(least, battery);
      most = std::max(most, battery);
      ++taken;
    }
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

 private:
  static constexpr adc_channel_t kChannel = ADC_CHANNEL_9;  // GPIO10, ADC1.
  // The battery's voltage is this many thousandths of the pin's.
  static constexpr int kDividerThousandths = 1559;
  // The number of readings averaged into one voltage.
  static constexpr int kReadings = 64;
  // The voltage that the converter's full reading represents where the chip
  // has no calibration of its own to apply: its nominal range at this
  // setting.
  static constexpr int kNominalFullScaleMv = 3100;
  static constexpr int kFullReading = 4095;

  adc_oneshot_unit_handle_t adc_ = nullptr;
  adc_cali_handle_t calibration_ = nullptr;
  bool started_ = false;
};

class EegoreadA4PowerPortImpl final : public DevicePower {
 public:
  [[nodiscard]] bool Start() noexcept override {
    if (ready_) {
      return true;
    }
    const auto bus = kEegoreadA4Board.Bus();
    if (bus == nullptr) {
      return false;
    }
    ReadyEegoreadA4Keys();
    if (!EegoreadA4MayHaveGauge()) {
      ready_ = pin_.Start();
      onPin_ = ready_;
      return ready_;
    }
    // The startup report can be the only caller. Retry a failed transfer
    // once here, and let a later Start try again if the bus is still down.
    for (int attempt = 0; attempt < 2 && !ready_; ++attempt) {
      ready_ = gauge_.Start(bus);
    }
    return ready_;
  }

  // Nobody has tried a lowered clock on this board, so the port refuses it.
  // Each part's code exempts its own pins from being switched off in light
  // sleep.
  [[nodiscard]] bool SetMode(core::PowerMode mode) noexcept override {
    if (!kEegoreadA4Board.Found()) {
      return mode == core::PowerMode::kAwake;
    }
    if (mode == core::PowerMode::kLightSleep) {
      // Without this, the device would switch itself off at its first light
      // sleep on the battery.
      KeepPinThroughSleep(kEegoreadA4PowerHold);
    }
    return SetModeAtFullSpeed(mode, kFullSpeedMhz, sleeps_);
  }

  [[nodiscard]] core::BatteryReading Battery() noexcept override {
    if (onPin_) {
      return pin_.Read();
    }
    std::uint16_t millivolts = 0;
    if (!ready_ || !gauge_.Millivolts(millivolts)) {
      return {};
    }
    return {.ok = true, .calibrated = true, .millivolts = millivolts, .least = millivolts, .most = millivolts};
  }

  // The gauge measures no current.
  [[nodiscard]] core::BatteryCurrent Current() noexcept override { return {}; }

  // A gauge without a usable value can hold more than 100 here.
  [[nodiscard]] std::optional<std::uint8_t> GaugePercent() noexcept override {
    std::uint8_t percent = 0;
    if (!ready_ || onPin_ || !gauge_.Percent(percent) || percent > 100) {
      return std::nullopt;
    }
    return percent;
  }

  [[nodiscard]] bool ExternalPower() noexcept override {
    return kEegoreadA4Board.Found() && (gpio_get_level(kEegoreadA4Charging) != 0 || usb_serial_jtag_is_connected());
  }

  [[nodiscard]] bool ConfirmOnBattery() noexcept override { return !ExternalPower(); }

  [[nodiscard]] bool ChargeDone() noexcept override {
    const auto now = static_cast<std::uint64_t>(esp_timer_get_time());
    if (!ready_ || (lookedAtCharge_ && now - lookedAtChargeUs_ < kLookAtChargeEveryUs)) {
      return charge_.Done();
    }
    lookedAtCharge_ = true;
    lookedAtChargeUs_ = now;
    if (gpio_get_level(kEegoreadA4Charging) != 0 || !usb_serial_jtag_is_connected()) {
      return charge_.Update(false, 0, now);
    }
    const core::BatteryReading battery = Battery();
    return battery.ok ? charge_.Update(true, battery.millivolts, now) : charge_.Done();
  }
  [[nodiscard]] const core::BatteryModel* Model() noexcept override { return &kEegoreadA4Battery; }
  // The application does not switch an A4 or an A4 Lite off by itself: that
  // needs the voltage at which its battery is empty, which no full discharge has
  // shown yet (docs/battery-calibration.md, The full discharge).
  [[nodiscard]] std::uint16_t SwitchOffUnderMv() noexcept override { return 0; }

  [[nodiscard]] core::SleepStats Sleeping() noexcept override { return sleeps_.Stats(); }

  bool CanSleep() noexcept override { return kEegoreadA4Board.Found(); }

  // On USB power the chip stays awake, so that a computer can still reach it,
  // and the Power key, held, restarts the chip (esp32/usb_wait.h). If USB
  // power goes meanwhile, the port switches the device off. On its battery,
  // the port switches it off at once.
  void Sleep() noexcept override {
    if (!kEegoreadA4Board.Found()) {
      return;
    }
    ParkEegoreadLight();
    ParkEegoreadTouch();
    StayAwakeOnUsbPower(*this, kEegoreadA4Power, 1);
    SwitchOff();
  }

  void SwitchOff() noexcept override {
    if (!kEegoreadA4Board.Found()) {
      return;
    }
    // Light sleep has no place in what follows.
    (void)SetMode(core::PowerMode::kAwake);
    ParkEegoreadLight();
    ParkEegoreadTouch();
    vTaskDelay(kBeforeOff);
    // Release the board's power, and hold the pin at that level through what
    // follows.
    gpio_set_level(kEegoreadA4PowerHold, 0);
    gpio_hold_en(kEegoreadA4PowerHold);
    gpio_deep_sleep_hold_en();
    // Where something else still powers the chip, this is its deepest sleep,
    // which the Power key ends. Either way, the firmware next starts from the
    // beginning.
    (void)esp_sleep_enable_ext0_wakeup(kEegoreadA4Power, 1);
    esp_deep_sleep_start();
  }

  EegoreadA4Gauge Gauge() noexcept {
    EegoreadA4Gauge result;
    if (ready_ && !onPin_) {
      std::uint8_t value = 0;
      if (gauge_.Version(value)) {
        result.version = value;
      }
      if (gauge_.Percent(value)) {
        result.percent = value;
      }
    }
    return result;
  }

 private:
  Cw2015 gauge_;
  BatteryPin pin_;
  LightSleepCount sleeps_;
  bool ready_ = false;
  bool onPin_ = false;  // An older unit: the pin measures the battery.
  // Whether the charge is done, and when the port last looked.
  ChargeEnd charge_{kFullMv};
  bool lookedAtCharge_ = false;
  std::uint64_t lookedAtChargeUs_ = 0;
};

EegoreadA4PowerPortImpl& Port() noexcept {
  static EegoreadA4PowerPortImpl instance;
  return instance;
}

constinit StartPress startPress{kEegoreadA4Power, 1};

}  // namespace

core::Power& EegoreadA4PowerPort() noexcept { return Port(); }

StartPress& EegoreadA4StartPress() noexcept { return startPress; }

EegoreadA4Gauge EegoreadA4ReadGauge() noexcept { return Port().Gauge(); }

}  // namespace bn::hw
