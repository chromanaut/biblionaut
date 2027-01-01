#include "metalio4/power.h"

#include <driver/usb_serial_jtag.h>
#include <esp_sleep.h>
#include <esp_task_wdt.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <cstdint>

#include "core/power.h"
#include "device_power.h"
#include "esp32/light_sleep.h"
#include "esp32/start_press.h"
#include "esp32/usb_wait.h"
#include "hw/usb_supply.h"
#include "metalio4/board.h"
#include "parts/bq27220.h"
#include "parts/gauge_charge.h"

// The power port of the Metalio E-Ink 4 (docs/metalio4.md, Power).
//
// The port reads no pin or register that shows USB power, so it reports USB
// power while the gauge measures a current into the battery, or while a
// computer is connected. The device sleeps by switching off: pulses on the
// expander's P13 make the board's own switch cut the power
// (PulseMetalio4Off()).

namespace bn::hw {

namespace {

constexpr int kFullSpeedMhz = 240;

// The time for the card to finish its last command before the power goes off.
constexpr TickType_t kBeforeOff = pdMS_TO_TICKS(200);

// An estimate (docs/battery-calibration.md): 97% of the 1,000 mAh that the
// maker's firmware states, and the E-Ink 4 Plus's table, because the maker
// charges both batteries to 4.4 V and uses the same curve for both.
constexpr core::BatteryModel kMetalio4Battery = {
    .capacityMah = 970,
    .millivoltsAtTenths = {3400, 3580, 3665, 3725, 3765, 3810, 3870, 3950, 4050, 4190, 4370},
};
// The lowest voltage of a full battery while USB power runs the device. The
// charger keeps the maker's settings, which charge to 4.4 V: an E-Ink 4 read
// 4,383 mV with 20 mA still charging it. A battery that rests at a lower
// voltage is not full by the model above.
constexpr std::uint16_t kFullMv = 4300;

class Metalio4PowerPortImpl final : public DevicePower {
 public:
  [[nodiscard]] bool Start() noexcept override {
    if (gauge_.Started()) {
      return true;
    }
    const auto bus = kMetalio4Board.Bus();
    if (bus == nullptr) {
      return false;
    }
    ReadyMetalio4Keys();
    return gauge_.Start(bus);
  }

  // Refuses a lowered clock, which has not been tried on this board. Each
  // part's code keeps its own pins on through light sleep. None of the chip's
  // pins keeps the board's power on.
  [[nodiscard]] bool SetMode(core::PowerMode mode) noexcept override {
    return kMetalio4Board.Found() ? SetModeAtFullSpeed(mode, kFullSpeedMhz, sleeps_) : mode == core::PowerMode::kAwake;
  }

  [[nodiscard]] core::BatteryReading Battery() noexcept override { return gauge_.Battery(); }
  [[nodiscard]] core::BatteryCurrent Current() noexcept override { return gauge_.Current(); }

  [[nodiscard]] bool ExternalPower() noexcept override {
    if (!kMetalio4Board.Found()) {
      return false;
    }
    // The loop calls this function in every turn, so SupplyPoll limits how often
    // it reads the gauge.
    return usb_serial_jtag_is_connected() ||
           (gauge_.Started() && supply_.Present(esp_timer_get_time(), [this] { return AskGauge(); }));
  }

  // Reads the gauge again, and first starts it if an earlier start failed.
  // Returns false if the gauge does not answer, because a charger may be
  // connected.
  [[nodiscard]] bool ConfirmOnBattery() noexcept override {
    return Start() && !usb_serial_jtag_is_connected() &&
           supply_.AskNow(esp_timer_get_time(), [this] { return AskGauge(); }) == Supply::kBattery;
  }

  [[nodiscard]] bool ChargeDone() noexcept override { return gauge_.Started() && charge_.Done(gauge_); }
  [[nodiscard]] const core::BatteryModel* Model() noexcept override { return &kMetalio4Battery; }
  // The application does not switch this board off when the battery is low,
  // because the voltage of its empty battery has not been measured
  // (docs/battery-calibration.md, The full discharge).
  [[nodiscard]] std::uint16_t SwitchOffUnderMv() noexcept override { return 0; }

  [[nodiscard]] core::SleepStats Sleeping() noexcept override { return sleeps_.Stats(); }

  bool CanSleep() noexcept override { return kMetalio4Board.Found(); }

  // Switches the device off. On USB power, it first waits, awake, until USB
  // power ends, so that a computer can still reach the chip. Meanwhile, holding
  // the power key restarts the chip (esp32/usb_wait.h).
  void Sleep() noexcept override {
    if (!kMetalio4Board.Found()) {
      return;
    }
    ReadyMetalio4Keys();
    StayAwakeOnUsbPower(*this, kMetalio4Power, 0);
    SwitchOff();
  }

  void SwitchOff() noexcept override {
    if (!kMetalio4Board.Found()) {
      return;
    }
    // Light sleep would lengthen the pulses that switch the board off.
    (void)SetMode(core::PowerMode::kAwake);
    ReadyMetalio4Keys();
    (void)esp_task_wdt_delete(nullptr);
    vTaskDelay(kBeforeOff);
    PulseMetalio4Off();
    // The board is still on, as it is while USB power keeps it on. The chip
    // enters deep sleep, which the power key ends. The firmware then starts
    // from the beginning.
    (void)esp_sleep_enable_ext0_wakeup(kMetalio4Power, 0);
    esp_deep_sleep_start();
  }

 private:
  // Returns Supply::kUsb if the gauge measures a current into the battery.
  Supply AskGauge() noexcept {
    std::int16_t milliamps = 0;
    if (!gauge_.Milliamps(milliamps)) {
      return Supply::kUnknown;
    }
    return milliamps > 0 ? Supply::kUsb : Supply::kBattery;
  }

  Bq27220 gauge_;
  GaugeCharge charge_{kFullMv};
  LightSleepCount sleeps_;
  SupplyPoll supply_;
};

constinit StartPress startPress{kMetalio4Power, 0};

}  // namespace

core::Power& Metalio4PowerPort() noexcept {
  static Metalio4PowerPortImpl instance;
  return instance;
}

StartPress& Metalio4StartPress() noexcept { return startPress; }

}  // namespace bn::hw
