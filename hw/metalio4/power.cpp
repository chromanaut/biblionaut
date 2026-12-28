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
#include "esp32/usb_wait.h"
#include "hw/usb_supply.h"
#include "metalio4/board.h"
#include "parts/bq27220.h"
#include "parts/gauge_charge.h"

// The power of the Metalio E-Ink 4.
//
// A BQ27220 gauge (parts/bq27220.h) measures the battery: its voltage, the
// current through it, and the charge it counts as left.
//
// The port reads no pin or register that shows whether USB power is present.
// The chip's USB unit can tell whether a computer is at the other end of the
// cable, and the gauge measures a current into the battery while it charges,
// so the port counts either as USB power. With a full battery on a wall
// charger it therefore reports none. While the battery charges, the gauge
// also shows when the charge is done (parts/gauge_charge.h).
//
// The board's own switch keeps its power on, and a train of pulses on the
// expander's P13 makes the switch cut it (PulseMetalio4Off(),
// metalio4/board.h). The power key then starts the board again through the
// board's own wiring. That is how the port switches the device off, and also
// how the device sleeps (Sleep()), as the X4 does.
//
// Between turns of the application's loop the chip can sleep lightly, once
// the application asks for it (SetMode()). While it is awake, its clock stays
// at full speed.

namespace bn::hw {

namespace {

constexpr int kFullSpeedMhz = 240;

// How long the card gets to finish its last command before the power goes.
constexpr TickType_t kBeforeOff = pdMS_TO_TICKS(200);

// An estimate, not a measurement (docs/battery-calibration.md): the E-Ink 4
// Plus's table, because the maker charges both to 4.4 V and gives both the
// same curve, and 97% of the 1,000 mAh that the maker's firmware states.
constexpr core::BatteryModel kMetalio4Battery = {
    .capacityMah = 970,
    .millivoltsAtTenths = {3400, 3580, 3665, 3725, 3765, 3810, 3870, 3950, 4050, 4190, 4370},
};
// The least that the full battery reads while USB power runs the device. The
// charger keeps the settings that the maker's firmware gave it, which charge
// to 4.4 V: an E-Ink 4 read 4,383 mV with 20 mA still going in. A battery that
// rests lower was not charged that far, and is not full by the model above.
constexpr std::uint16_t kFullMv = 4300;

class Metalio4PowerPortImpl final : public DevicePower {
 public:
  [[nodiscard]] bool Start() noexcept override {
    if (ready_) {
      return true;
    }
    const auto bus = kMetalio4Board.Bus();
    if (bus == nullptr) {
      return false;
    }
    ReadyMetalio4Keys();
    ready_ = gauge_.Start(bus);
    return ready_;
  }

  // Nobody has tried a lowered clock on this board, so the port refuses it.
  // Each part's code exempts its own pins from being switched off in light
  // sleep. The board's power depends on none of the chip's pins.
  [[nodiscard]] bool SetMode(core::PowerMode mode) noexcept override {
    return kMetalio4Board.Found() ? SetModeAtFullSpeed(mode, kFullSpeedMhz, sleeps_) : mode == core::PowerMode::kAwake;
  }

  [[nodiscard]] core::BatteryReading Battery() noexcept override {
    std::uint16_t millivolts = 0;
    if (!ready_ || !gauge_.Millivolts(millivolts)) {
      return {};
    }
    return {.ok = true, .calibrated = true, .millivolts = millivolts, .least = millivolts, .most = millivolts};
  }

  [[nodiscard]] core::BatteryCurrent Current() noexcept override {
    std::int16_t milliamps = 0;
    std::uint16_t mah = 0;
    std::uint16_t fullMah = 0;
    std::uint16_t percent = 0;
    std::int16_t countedOut = 0;
    if (!ready_ || !gauge_.Milliamps(milliamps) || !gauge_.RemainingMah(mah) || !gauge_.FullMah(fullMah) ||
        !gauge_.Percent(percent) || !gauge_.CountedOutMah(countedOut)) {
      return {};
    }
    return {.ok = true,
            .milliamps = milliamps,
            .remainingMah = mah,
            .fullMah = fullMah,
            .percent = percent,
            .countedOutMah = countedOut};
  }

  [[nodiscard]] bool ExternalPower() noexcept override {
    if (!kMetalio4Board.Found()) {
      return false;
    }
    // The loop calls this at every turn, so the gauge's answer serves for a
    // while (SupplyPoll).
    return usb_serial_jtag_is_connected() ||
           (ready_ && supply_.Present(esp_timer_get_time(), [this] { return AskGauge(); }));
  }

  // Asks the gauge afresh, and starts it first if it did not answer at the
  // start: without an answer, nothing shows that a charger is not connected.
  [[nodiscard]] bool ConfirmOnBattery() noexcept override {
    return Start() && !usb_serial_jtag_is_connected() &&
           supply_.AskNow(esp_timer_get_time(), [this] { return AskGauge(); }) == Supply::kBattery;
  }

  [[nodiscard]] bool ChargeDone() noexcept override { return ready_ && charge_.Done(gauge_); }
  [[nodiscard]] const core::BatteryModel* Model() noexcept override { return &kMetalio4Battery; }
  [[nodiscard]] std::uint16_t SwitchOffUnderMv() noexcept override { return 0; }

  [[nodiscard]] core::SleepStats Sleeping() noexcept override { return sleeps_.Stats(); }

  bool CanSleep() noexcept override { return kMetalio4Board.Found(); }

  // On USB power the chip stays awake, so that a computer can still reach it,
  // and the power key, held, restarts the chip (esp32/usb_wait.h). If USB
  // power goes meanwhile, the port switches the device off. On its battery,
  // the port switches it off at once.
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
    // Light sleep would stretch the pulses that switch the board off.
    (void)SetMode(core::PowerMode::kAwake);
    ReadyMetalio4Keys();
    (void)esp_task_wdt_delete(nullptr);
    vTaskDelay(kBeforeOff);
    PulseMetalio4Off();
    // The board is still on, as it is while USB power keeps it on. This is
    // the chip's deepest sleep, which the power key ends, and the firmware
    // next starts from the beginning.
    (void)esp_sleep_enable_ext0_wakeup(kMetalio4Power, 0);
    esp_deep_sleep_start();
  }

 private:
  // USB power, if the gauge measures a current into the battery.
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
  bool ready_ = false;
  SupplyPoll supply_;
};

}  // namespace

core::Power& Metalio4PowerPort() noexcept {
  static Metalio4PowerPortImpl instance;
  return instance;
}

}  // namespace bn::hw
