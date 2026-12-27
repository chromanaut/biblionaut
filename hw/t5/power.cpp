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

#include "device_traits.h"
#include "esp32/bring_up.h"
#include "esp32/light_sleep.h"
#include "parts/bq27220.h"
#include "t5/board.h"
#include "t5/light.h"

// The T5's power.
//
// A BQ27220 gauge (parts/bq27220.h) measures its battery, and a
// BQ25896 charges it. The charger also reports whether USB power is present
// and can disconnect the battery. Both are on the board's I2C bus
// (t5/board.h). The charger's registers are as in TI's datasheet (SLUSC76C,
// section 9.4).
//
// Between turns the chip sleeps lightly while the application is idle, if
// the application asks for it (SetMode()). Its pins keep their state in light
// sleep where something outside the chip depends on them: the I2C bus
// (t5/board.cpp), the card (t5/card_bus.cpp), BOOT (t5/input.cpp) and the
// front light, whose PWM goes on (esp32/light_pwm.h). The expander keeps the
// panel's power chip asleep whatever the processor does.
//
// The power key wakes the board but the firmware cannot read it, so the book
// menu offers Sleep.
//
// Switching off uses the charger's ship mode: on battery, the board then
// has no power at all until the power key is pressed or USB power arrives,
// and the device then starts from nothing. While USB power is present, the
// charger powers the board from it whatever the firmware commands, and
// would only stop charging, so the port leaves the device on.

namespace bn::hw {

namespace {

// The chip's clock, which the port never lowers.
constexpr int kFullSpeedMhz = 240;

constexpr std::uint8_t kCharger = 0x6B;

// REG0B, the charger's status. Bit 2, PG_STAT: the input is present and
// good. Bits 4 and 3, CHRG_STAT: 11 when the charge has terminated, the
// battery full.
constexpr std::uint8_t kChargerStatus = 0x0B;
constexpr unsigned kPowerGood = 0x04U;
constexpr unsigned kChargeStateMask = 0x18U;
constexpr unsigned kChargeTerminated = 0x18U;

// The T5's battery, as measured on a T5 that ran from full until its
// battery read 3,400 mV, awake, with its front light on and its panel
// refreshing every 10 s half the time (docs/power.md, How much charge is
// left). It gave 1,462 mAh; the voltages are those at each tenth of that.
constexpr core::BatteryModel kT5Battery = {
    .capacityMah = 1460,
    .millivoltsAtTenths = {3398, 3484, 3542, 3577, 3603, 3636, 3698, 3776, 3865, 3963, 4098},
};
// The end of the discharge run that gave the model above.
constexpr std::uint16_t kSwitchOffUnderMv = 3400;

// REG09. Bit 5, BATFET_DIS: disconnects the battery, which is ship mode.
// Bit 3, BATFET_DLY: if set, the disconnect happens only after 10 to 15 s.
constexpr std::uint8_t kChargerControl = 0x09;
constexpr unsigned kBatteryOff = 0x20U;
constexpr unsigned kBatteryOffLater = 0x08U;

// The loop calls ExternalPower() at every turn, but the port queries the
// charger only this often.
constexpr std::int64_t kAskChargerEveryUs = 250'000;
// How long the card gets to finish its last command before the power goes
// (as on the X4).
constexpr TickType_t kBeforeOff = pdMS_TO_TICKS(200);
// Longer than the board takes to lose its power once the battery is
// disconnected.
constexpr TickType_t kAfterOff = pdMS_TO_TICKS(1000);

class T5PowerPort final : public core::Power {
 public:
  [[nodiscard]] bool Start() noexcept override {
    if (ready_) {
      return true;
    }
    i2c_master_bus_handle_t bus = kT5Board.Bus();
    if (bus == nullptr) {
      return false;
    }
    // Retrying the gauge must leave a running charger alone.
    if (charger_ == nullptr) {
      (void)AddI2cPart(bus, kCharger, charger_);
    }
    ready_ = gauge_.Start(bus);
    return ready_;
  }

  // Nobody has tried a lowered clock on this board.
  [[nodiscard]] bool SetMode(core::PowerMode mode) noexcept override {
    return kT5Board.Found() ? SetModeAtFullSpeed(mode, kFullSpeedMhz, sleeps_) : mode == core::PowerMode::kAwake;
  }

  // The gauge's own measurement, made with its own calibration. The gauge
  // measures once a second, so a single reading is enough.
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
    const std::int64_t now = esp_timer_get_time();
    if (!asked_ || now - askedUs_ >= kAskChargerEveryUs) {
      (void)ReadSupply();
    }
    return external_;
  }

  [[nodiscard]] bool ConfirmOnBattery() noexcept override { return ReadSupply() && !external_; }

  // From the same reading of the charger's status as ExternalPower().
  [[nodiscard]] bool ChargeDone() noexcept override {
    static_cast<void>(ExternalPower());
    return chargeDone_;
  }

  [[nodiscard]] const core::BatteryModel* Model() noexcept override { return &kT5Battery; }
  [[nodiscard]] std::uint16_t SwitchOffUnderMv() noexcept override { return kSwitchOffUnderMv; }

  [[nodiscard]] core::SleepStats Sleeping() noexcept override { return sleeps_.Stats(); }

  bool CanSleep() noexcept override { return kT5Board.Found() && charger_ != nullptr; }
  [[nodiscard]] core::PowerControls Controls() const noexcept override { return SystemTraits().power; }

  // Sleep restarts the processor if USB keeps it powered. Avoid restarting
  // a power check that just tried to switch the board off.
  [[nodiscard]] bool CanSleepAfterFailedShutdown() noexcept override { return CanSleep() && ConfirmOnBattery(); }

  void Sleep() noexcept override {
    if (!CanSleep()) {
      return;
    }
    SwitchOff();
    // USB may have arrived while the panel refreshed, or the charger may
    // have refused the command. The reader has ended its run and cannot
    // see the power key, so start it again.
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
  // Polling may reuse the last reading. Only a successful read now can
  // authorize sleep or a write to the charger's battery switch.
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
  bool ready_ = false;
};

}  // namespace

core::Power& T5Power() noexcept {
  static T5PowerPort instance;
  return instance;
}

}  // namespace bn::hw
