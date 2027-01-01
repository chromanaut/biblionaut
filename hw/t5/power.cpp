#include "t5/power.h"

#include <driver/i2c_master.h>
#include <esp_err.h>
#include <esp_rom_sys.h>
#include <esp_system.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <array>
#include <cstdint>

#include "device_power.h"
#include "esp32/bring_up.h"
#include "esp32/light_sleep.h"
#include "parts/bq27220.h"
#include "t5/board.h"
#include "t5/light.h"

// docs/t5.md (Power, Light sleep while reading) describes the T5's power. The
// charger's registers are as in TI's datasheet for the BQ25896 (SLUSC76C,
// section 9.4).
//
// Each driver sets the state of its own pins in light sleep: t5/board.cpp for
// the I2C bus, t5/card_bus.cpp for the card, t5/input.cpp for BOOT, and
// esp32/light_pwm.cpp for the front light.

namespace bn::hw {

namespace {

// The chip's clock, which the port never lowers.
constexpr int kFullSpeedMhz = 240;

constexpr std::uint8_t kCharger = 0x6B;

// REG0B, the charger's status. Bit 2, PG_STAT, is set while USB power is
// present and good. Bits 4 and 3, CHRG_STAT, are 11 once the battery is full.
constexpr std::uint8_t kChargerStatus = 0x0B;
constexpr unsigned kPowerGood = 0x04U;
constexpr unsigned kChargeStateMask = 0x18U;
constexpr unsigned kChargeTerminated = 0x18U;

// The T5's battery, as measured in one discharge of a T5 from full to
// kSwitchOffUnderMv (docs/battery-calibration.md, Where the models come from).
constexpr core::BatteryModel kT5Battery = {
    .capacityMah = 1460,
    .millivoltsAtTenths = {3398, 3484, 3542, 3577, 3603, 3636, 3698, 3776, 3865, 3963, 4098},
};
// The voltage at which that discharge ended.
constexpr std::uint16_t kSwitchOffUnderMv = 3400;

// REG09. Bit 5, BATFET_DIS, disconnects the battery (ship mode). If bit 3,
// BATFET_DLY, is set, the charger waits 10 to 15 s before it does so.
constexpr std::uint8_t kChargerControl = 0x09;
constexpr unsigned kBatteryOff = 0x20U;
constexpr unsigned kBatteryOffLater = 0x08U;

// The shortest time between two reads of the charger for ExternalPower(), which
// the loop calls at every turn.
constexpr std::int64_t kAskChargerEveryUs = 250'000;
// The time for the card to finish its last command before the power goes off.
constexpr TickType_t kBeforeOff = pdMS_TO_TICKS(200);
// Longer than the board keeps its power once the charger has disconnected the
// battery.
constexpr TickType_t kAfterOff = pdMS_TO_TICKS(1000);

class T5PowerPort final : public DevicePower {
 public:
  [[nodiscard]] bool Start() noexcept override {
    if (gauge_.Started()) {
      return true;
    }
    i2c_master_bus_handle_t bus = kT5Board.Bus();
    if (bus == nullptr) {
      return false;
    }
    // If the gauge fails, a later Start() tries the gauge again, but must not
    // add the charger to the bus twice.
    if (charger_ == nullptr) {
      (void)AddI2cPart(bus, kCharger, charger_);
    }
    return gauge_.Start(bus);
  }

  // Refuses a lower clock, which nobody has tried on this board.
  [[nodiscard]] bool SetMode(core::PowerMode mode) noexcept override {
    return kT5Board.Found() ? SetModeAtFullSpeed(mode, kFullSpeedMhz, sleeps_) : mode == core::PowerMode::kAwake;
  }

  [[nodiscard]] core::BatteryReading Battery() noexcept override { return gauge_.Battery(); }
  [[nodiscard]] core::BatteryCurrent Current() noexcept override { return gauge_.Current(); }

  [[nodiscard]] bool ExternalPower() noexcept override {
    const std::int64_t now = esp_timer_get_time();
    if (!asked_ || now - askedUs_ >= kAskChargerEveryUs) {
      (void)ReadSupply();
    }
    return external_;
  }

  [[nodiscard]] bool ConfirmOnBattery() noexcept override { return ReadSupply() && !external_; }

  // ExternalPower() reads the charger if its last reading is too old, and sets
  // chargeDone_ too.
  [[nodiscard]] bool ChargeDone() noexcept override {
    static_cast<void>(ExternalPower());
    return chargeDone_;
  }

  [[nodiscard]] const core::BatteryModel* Model() noexcept override { return &kT5Battery; }
  [[nodiscard]] std::uint16_t SwitchOffUnderMv() noexcept override { return kSwitchOffUnderMv; }

  [[nodiscard]] core::SleepStats Sleeping() noexcept override { return sleeps_.Stats(); }

  bool CanSleep() noexcept override { return kT5Board.Found() && charger_ != nullptr; }

  // Sleep() restarts the processor if USB power keeps the board on, and that
  // restart would end a power check that has just tried to switch the board
  // off. So this function returns true only if a new check confirms battery
  // power.
  [[nodiscard]] bool CanSleepAfterFailedShutdown() noexcept override { return CanSleep() && ConfirmOnBattery(); }

  void Sleep() noexcept override {
    if (!CanSleep()) {
      return;
    }
    SwitchOff();
    // The board is still powered: USB power arrived during the last refresh, or
    // the charger did not accept the command. The application has stopped, and
    // the firmware cannot read the power key, so only a restart makes the
    // device usable again.
    esp_rom_printf("T5: still powered after sleep request, restarting\n");
    esp_restart();
  }

  void SwitchOff() noexcept override {
    vTaskDelay(kBeforeOff);
    std::uint8_t control = 0;
    if (!ReadCharger(kChargerControl, control) || !ConfirmOnBattery()) {
      return;
    }
    StopT5Light();
    const unsigned off = (unsigned{control} | kBatteryOff) & ~kBatteryOffLater;
    const std::array<std::uint8_t, 2> bytes = {kChargerControl, static_cast<std::uint8_t>(off)};
    (void)i2c_master_transmit(charger_, bytes.data(), bytes.size(), kBoardI2cTimeoutMs);
    vTaskDelay(kAfterOff);
  }

 private:
  // Reads the charger's status now. Returns false, and keeps the last results,
  // if the charger does not answer. ConfirmOnBattery() needs a successful read,
  // because a stale result could let the port disconnect the battery while USB
  // power is present.
  bool ReadSupply() noexcept {
    asked_ = true;
    askedUs_ = esp_timer_get_time();
    std::uint8_t status = 0;
    if (!ReadCharger(kChargerStatus, status)) {
      return false;
    }
    external_ = (unsigned{status} & kPowerGood) != 0;
    chargeDone_ = external_ && (unsigned{status} & kChargeStateMask) == kChargeTerminated;
    return true;
  }

  bool ReadCharger(std::uint8_t reg, std::uint8_t& value) noexcept {
    return charger_ != nullptr &&
           i2c_master_transmit_receive(charger_, &reg, 1, &value, 1, kBoardI2cTimeoutMs) == ESP_OK;
  }

  LightSleepCount sleeps_;
  Bq27220 gauge_;
  i2c_master_dev_handle_t charger_ = nullptr;
  std::int64_t askedUs_ = 0;
  bool asked_ = false;
  bool external_ = false;
  bool chargeDone_ = false;
};

}  // namespace

core::Power& T5Power() noexcept {
  static T5PowerPort instance;
  return instance;
}

}  // namespace bn::hw
