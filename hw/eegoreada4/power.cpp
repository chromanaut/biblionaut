#include "eegoreada4/power.h"

#include <driver/gpio.h>
#include <driver/usb_serial_jtag.h>
#include <esp_adc/adc_oneshot.h>
#include <esp_sleep.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <cstdint>
#include <optional>

#include "core/power.h"
#include "device_power.h"
#include "eegoreada4/board.h"
#include "eegoreada4/cw2015.h"
#include "eegoreada4/light.h"
#include "eegoreada4/touch.h"
#include "esp32/analog_pin.h"
#include "esp32/light_sleep.h"
#include "esp32/loop.h"
#include "esp32/start_press.h"
#include "esp32/usb_wait.h"
#include "hw/charge_end.h"

// The power port of the Eegoread A4 and A4 Lite (docs/eegoreada4.md, Power).
//
// The CW2015 gauge measures the battery. An older unit has no gauge, and its
// battery's voltage reaches GPIO10 through a divider while GPIO6 is high
// (eegoreada4/board.cpp). The pin and the divider come from FreeInk's SDK,
// which reports a unit that read 4,120 to 4,080 mV that way (THIRD_PARTY.md).
// This firmware has not run on an older unit.
//
// No known pin shows USB power, so the port reports USB power while the battery
// charges or a computer is connected. The device sleeps by switching
// off: while GPIO4 is low, the board has no power from the battery.

namespace bn::hw {

namespace {

constexpr int kFullSpeedMhz = 240;

// The time for the card to finish its last command before the power goes off.
constexpr TickType_t kBeforeOff = pdMS_TO_TICKS(200);

// An estimate (docs/battery-calibration.md): the PaperS3's table, and 97% of
// the rated 2,000 mAh. Only an older unit uses the table, because the level
// otherwise comes from the gauge's percentage.
constexpr core::BatteryModel kEegoreadA4Battery = {
    .capacityMah = 1950,
    .millivoltsAtTenths = {3400, 3645, 3720, 3755, 3775, 3805, 3855, 3905, 3965, 4045, 4130},
};
// The lowest voltage of a full battery while USB power runs the device.
constexpr std::uint16_t kFullMv = 4050;
// The interval between measurements for ChargeDone(), which the power check
// calls in every turn of the loop.
constexpr std::uint64_t kLookAtChargeEveryUs = 1'000'000;

// The battery's pin on an older unit.
constexpr adc_channel_t kBattery = ADC_CHANNEL_9;  // GPIO10, ADC1.
// The battery's voltage is this many thousandths of the pin's.
constexpr int kDividerThousandths = 1559;
// The nominal range of the chip's converter.
constexpr int kNominalFullScaleMv = 3100;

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
    // The startup report may be the only caller, so retry a failed transfer
    // once here. A later call to Start() tries again.
    for (int attempt = 0; attempt < 2 && !ready_; ++attempt) {
      ready_ = gauge_.Start(bus);
    }
    return ready_;
  }

  // Refuses a lowered clock, which has not been tried on this board. Each
  // part's code keeps its own pins on through light sleep.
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
      return pin_.MeasureBattery(kDividerThousandths);
    }
    std::uint16_t millivolts = 0;
    if (!ready_ || !gauge_.Millivolts(millivolts)) {
      return {};
    }
    return {.ok = true, .calibrated = true, .millivolts = millivolts, .least = millivolts, .most = millivolts};
  }

  // The gauge measures no current.
  [[nodiscard]] core::BatteryCurrent Current() noexcept override { return {}; }

  // A gauge without a usable estimate can return more than 100.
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
  // The application does not switch this board off when the battery is low,
  // because the voltage of its empty battery has not been measured
  // (docs/battery-calibration.md, The full discharge).
  [[nodiscard]] std::uint16_t SwitchOffUnderMv() noexcept override { return 0; }

  [[nodiscard]] core::SleepStats Sleeping() noexcept override { return sleeps_.Stats(); }

  bool CanSleep() noexcept override { return kEegoreadA4Board.Found(); }

  // Switches the device off. On USB power, it first waits, awake, until USB
  // power ends, so that a computer can still reach the chip. Meanwhile, holding
  // Power restarts the chip (esp32/usb_wait.h).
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
    // The chip must not sleep lightly during the delay below.
    (void)SetMode(core::PowerMode::kAwake);
    ParkEegoreadLight();
    ParkEegoreadTouch();
    vTaskDelay(kBeforeOff);
    // Switch the board's power off, and hold the pin low through deep sleep.
    gpio_set_level(kEegoreadA4PowerHold, 0);
    gpio_hold_en(kEegoreadA4PowerHold);
    gpio_deep_sleep_hold_en();
    // If something else still powers the chip, it enters deep sleep, which the
    // Power key ends. The firmware then starts from the beginning.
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
  VoltagePin pin_{kBattery, kNominalFullScaleMv};
  LightSleepCount sleeps_;
  bool ready_ = false;
  bool onPin_ = false;  // Whether this is an older unit, whose battery `pin_` measures.
  // Whether the charge is done, and when the port last measured.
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
