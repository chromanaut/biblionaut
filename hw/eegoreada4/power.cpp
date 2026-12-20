#include "eegoreada4/power.h"

#include <driver/gpio.h>
#include <driver/usb_serial_jtag.h>
#include <esp_sleep.h>
#include <esp_system.h>
#include <esp_task_wdt.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <cstdint>

#include "core/input.h"
#include "eegoreada4/board.h"
#include "eegoreada4/cw2015.h"
#include "eegoreada4/light.h"
#include "eegoreada4/touch.h"

// The power of the Eegoread A4 and A4 Lite.
//
// A CW2015 gauge measures the battery's voltage and works out its charge. It
// measures no current, so the port reports none. An older unit has no gauge,
// and the port then reads nothing of the battery.
//
// No pin is known that shows whether USB power is present. The charger holds
// GPIO11 high while it charges, and the chip's USB unit can tell whether a
// computer is at the other end of the cable, so the port counts either as USB
// power. With a full battery on a wall charger it therefore reports none.
//
// GPIO4 keeps the board's power on while it is high. The port switches the
// device off by pulling the pin low, as the maker's firmware does when the
// battery is empty, and the Power key starts it again through the board's own
// wiring. That is also how the device sleeps (Sleep()), as the X4 does.

namespace bn::hw {

namespace {

// How long the card gets to finish its last command before the power goes.
constexpr TickType_t kBeforeOff = pdMS_TO_TICKS(200);

// How often Sleep() looks at the Power key while it waits awake on USB power.
constexpr TickType_t kKeyLookTicks = pdMS_TO_TICKS(20);

bool PowerKeyDown() noexcept { return gpio_get_level(kEegoreadA4Power) != 0; }

class EegoreadA4PowerPortImpl final : public core::Power {
 public:
  [[nodiscard]] bool Start() noexcept override {
    if (ready_) {
      return true;
    }
    if (!EegoreadA4MayHaveGauge()) {
      return false;
    }
    ReadyEegoreadA4Keys();
    // The startup report can be the only caller. Retry a failed transfer
    // once here, and let a later Start try again if the bus is still down.
    const auto bus = EegoreadA4Bus();
    for (int attempt = 0; attempt < 2 && !ready_; ++attempt) {
      ready_ = gauge_.Start(bus);
    }
    return ready_;
  }

  [[nodiscard]] bool SetMode(core::PowerMode mode) noexcept override { return mode == core::PowerMode::kAwake; }

  [[nodiscard]] core::BatteryReading Battery() noexcept override {
    std::uint16_t millivolts = 0;
    if (!ready_ || !gauge_.Millivolts(millivolts)) {
      return {};
    }
    return {.ok = true, .calibrated = true, .millivolts = millivolts, .least = millivolts, .most = millivolts};
  }

  // The gauge measures no current.
  [[nodiscard]] core::BatteryCurrent Current() noexcept override { return {}; }

  [[nodiscard]] bool ExternalPower() noexcept override {
    return IsEegoreadA4() && (gpio_get_level(kEegoreadA4Charging) != 0 || usb_serial_jtag_is_connected());
  }

  [[nodiscard]] bool ConfirmOnBattery() noexcept override { return !ExternalPower(); }

  // The charger's pin shows only whether it charges.
  [[nodiscard]] bool ChargeDone() noexcept override { return false; }
  [[nodiscard]] const core::BatteryModel* Model() noexcept override { return nullptr; }
  [[nodiscard]] std::uint16_t SwitchOffUnderMv() noexcept override { return 0; }

  [[nodiscard]] core::SleepStats Sleeping() noexcept override { return {}; }

  bool CanSleep() noexcept override { return IsEegoreadA4(); }

  // On USB power the chip stays awake, so that a computer can still reach it,
  // and the port looks at the Power key every kKeyLookTicks: the key held for
  // core::kHoldUs restarts the chip. If USB power goes meanwhile, the port
  // switches the device off. On its battery, the port switches it off at once.
  void Sleep() noexcept override {
    if (!IsEegoreadA4()) {
      return;
    }
    ParkEegoreadLight();
    ParkEegoreadTouch();
    // This call does not return, so the loop's task leaves the watchdog.
    (void)esp_task_wdt_delete(nullptr);
    // The press that asked for sleep ends first.
    while (PowerKeyDown()) {
      vTaskDelay(kKeyLookTicks);
    }
    std::int64_t downSince = -1;
    while (ExternalPower()) {
      const std::int64_t now = esp_timer_get_time();
      if (!PowerKeyDown()) {
        downSince = -1;
      } else if (downSince < 0) {
        downSince = now;
      } else if (static_cast<std::uint64_t>(now - downSince) >= core::kHoldUs) {
        esp_restart();
      }
      vTaskDelay(kKeyLookTicks);
    }
    SwitchOff();
  }

  void SwitchOff() noexcept override {
    if (!IsEegoreadA4()) {
      return;
    }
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
    if (ready_) {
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
  bool ready_ = false;
};

EegoreadA4PowerPortImpl& Port() noexcept {
  static EegoreadA4PowerPortImpl instance;
  return instance;
}

}  // namespace

core::Power& EegoreadA4PowerPort() noexcept { return Port(); }

EegoreadA4Gauge EegoreadA4ReadGauge() noexcept { return Port().Gauge(); }

}  // namespace bn::hw
