#include "t5/power.h"

#include <driver/i2c_master.h>
#include <esp_err.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <array>
#include <cstdint>

#include "esp32/battery_gauge.h"
#include "t5/board.h"

// The T5's power.
//
// Its battery is measured by a BQ27220 gauge (esp32/battery_gauge.h) and
// charged by a BQ25896, which also says whether USB power is there and can
// let go of the battery; both are on the board's I2C bus (t5/board.h). The
// charger's registers are TI's datasheet's (SLUSC76C, section 9.4).
//
// It stays awake and at full speed, and its Power key is not the
// firmware's to read: the ways of spending idle time, and sleep at a
// press, are not done yet.
//
// Switching off is the charger's ship mode: on its battery the board then
// has no power at all until the power key is pressed or USB power comes,
// which is a start from nothing. With USB power there the charger feeds the
// board from it whatever it is told, and would only stop charging, so the
// device is left on.

namespace bn::hw {

namespace {

constexpr std::uint8_t kCharger = 0x6B;
constexpr std::uint32_t kClockHz = 400000;
// A timeout under FreeRTOS's tick is none (as in t5/board.cpp).
constexpr int kTimeoutMs = 20;

// REG0B, the charger's status. Bit 2, PG_STAT: the input is there and good.
constexpr std::uint8_t kChargerStatus = 0x0B;
constexpr unsigned kPowerGood = 0x04U;
// REG09. Bit 5, BATFET_DIS: lets go of the battery, which is ship mode.
// Bit 3, BATFET_DLY: if set, only after 10 to 15 s.
constexpr std::uint8_t kChargerControl = 0x09;
constexpr unsigned kBatteryOff = 0x20U;
constexpr unsigned kBatteryOffLater = 0x08U;

// ExternalPower() is asked at every turn of the loop, and the charger only
// this often.
constexpr std::int64_t kAskChargerEveryUs = 250'000;
// How long the card is given to finish what it was last told, before the
// power goes (as on the X4).
constexpr TickType_t kBeforeOff = pdMS_TO_TICKS(200);
// Longer than the board takes to lose its power once the battery is let go.
constexpr TickType_t kAfterOff = pdMS_TO_TICKS(1000);

class T5PowerPort final : public core::Power {
 public:
  [[nodiscard]] bool Start() noexcept override {
    if (started_) {
      return ready_;
    }
    started_ = true;
    i2c_master_bus_handle_t bus = T5Bus();
    if (bus == nullptr) {
      return false;
    }
    i2c_device_config_t config = {};
    config.dev_addr_length = I2C_ADDR_BIT_LEN_7;
    config.device_address = kCharger;
    config.scl_speed_hz = kClockHz;
    if (i2c_master_bus_add_device(bus, &config, &charger_) != ESP_OK) {
      charger_ = nullptr;
    }
    std::uint16_t millivolts = 0;
    ready_ = gauge_.Start(bus) && gauge_.Millivolts(millivolts);
    return ready_;
  }

  [[nodiscard]] bool SetMode(core::PowerMode mode) noexcept override { return mode == core::PowerMode::kAwake; }

  // The gauge's own measurement, made with its own calibration. It
  // measures once a second, so one reading is all there is to take.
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
    if (!ready_ || !gauge_.Milliamps(milliamps) || !gauge_.RemainingMah(mah)) {
      return {};
    }
    return {.ok = true, .milliamps = milliamps, .remainingMah = mah};
  }

  [[nodiscard]] bool ExternalPower() noexcept override {
    const std::int64_t now = esp_timer_get_time();
    if (asked_ && now - askedUs_ < kAskChargerEveryUs) {
      return external_;
    }
    std::uint8_t status = 0;
    if (ReadCharger(kChargerStatus, status)) {
      external_ = (unsigned{status} & kPowerGood) != 0;
      asked_ = true;
      askedUs_ = now;
    }
    return external_;
  }

  [[nodiscard]] core::SleepStats Sleeping() noexcept override { return {}; }

  bool CanSleep() noexcept override { return false; }
  void Sleep() noexcept override {}

  void SwitchOff() noexcept override {
    vTaskDelay(kBeforeOff);
    asked_ = false;
    if (charger_ == nullptr || ExternalPower()) {
      return;
    }
    std::uint8_t control = 0;
    if (ReadCharger(kChargerControl, control)) {
      const unsigned off = (unsigned{control} | kBatteryOff) & ~kBatteryOffLater;
      const std::array<std::uint8_t, 2> bytes = {kChargerControl, static_cast<std::uint8_t>(off)};
      (void)i2c_master_transmit(charger_, bytes.data(), bytes.size(), kTimeoutMs);
      vTaskDelay(kAfterOff);
    }
    // Still running: the charger did not take it, and the device stays on.
    // (The chip's deepest sleep would draw less, but its code is kept in
    // the internal RAM, about 2.5 KB of it, for what should not happen.)
  }

 private:
  bool ReadCharger(std::uint8_t reg, std::uint8_t& value) noexcept {
    return charger_ != nullptr && i2c_master_transmit_receive(charger_, &reg, 1, &value, 1, kTimeoutMs) == ESP_OK;
  }

  BatteryGauge gauge_;
  i2c_master_dev_handle_t charger_ = nullptr;
  std::int64_t askedUs_ = 0;
  bool asked_ = false;
  bool external_ = false;
  bool started_ = false;
  bool ready_ = false;
};

}  // namespace

core::Power& T5Power() noexcept {
  static T5PowerPort instance;
  return instance;
}

}  // namespace bn::hw
