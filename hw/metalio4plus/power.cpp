#include "metalio4plus/power.h"

#include <driver/i2c_master.h>
#include <esp_err.h>
#include <esp_timer.h>

#include <cstdint>

#include "esp32/battery_gauge.h"
#include "metalio4plus/board.h"

// The E-Ink 4 Plus's power.
//
// A BQ27220 gauge (esp32/battery_gauge.h) measures its battery, and a
// CX25601N charges it. The charger also reports whether USB power is
// present. Both are on the board's I2C bus (metalio4plus/board.h). The
// charger's registers are as the maker's firmware reads them
// (main/boards/common/power/cx25601n/cx25601n.cc): its part in register
// 0x38, and in its status register, 0x1E, its input in bits 0 to 2 and its
// charging in bits 3 and 4. This code only reads the charger, and leaves it
// as the maker's firmware set it up.
//
// The device stays awake and at full speed, and the port cannot switch it
// off yet: the maker's firmware does that with a train of pulses on the
// expander's P13, which this firmware does not send.

namespace bn::hw {

namespace {

constexpr std::uint8_t kCharger = 0x6B;
constexpr std::uint8_t kChargerStatus = 0x1E;
constexpr std::uint8_t kChargerPart = 0x38;
constexpr std::uint32_t kClockHz = 400000;
// A timeout shorter than FreeRTOS's tick is no time at all (as in
// t5/board.cpp).
constexpr int kTimeoutMs = 20;

constexpr unsigned kInputMask = 0x07U;
constexpr unsigned kInputNone = 0;
constexpr unsigned kInputOtg = 7;
constexpr unsigned kChargingShift = 3;
constexpr unsigned kChargingMask = 0x03U;

// The loop calls ExternalPower() at every turn, but the port queries the
// charger only this often.
constexpr std::int64_t kAskChargerEveryUs = 250'000;

class Metalio4PlusPowerPort final : public core::Power {
 public:
  [[nodiscard]] bool Start() noexcept override {
    if (started_) {
      return ready_;
    }
    started_ = true;
    i2c_master_bus_handle_t bus = Metalio4PlusBus();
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

  // USB power is present when the charger reports an input that is not its
  // own output (OTG).
  [[nodiscard]] bool ExternalPower() noexcept override {
    const std::int64_t now = esp_timer_get_time();
    if (asked_ && now - askedUs_ < kAskChargerEveryUs) {
      return external_;
    }
    std::uint8_t status = 0;
    if (ReadCharger(kChargerStatus, status)) {
      const unsigned input = unsigned{status} & kInputMask;
      external_ = input != kInputNone && input != kInputOtg;
      asked_ = true;
      askedUs_ = now;
    }
    return external_;
  }

  // Of the charger's states, none is known to mean that the charge is done
  // (ChargerStateName()), and no run has measured the battery yet.
  [[nodiscard]] bool ChargeDone() noexcept override { return false; }
  [[nodiscard]] const core::BatteryModel* Model() noexcept override { return nullptr; }

  [[nodiscard]] core::SleepStats Sleeping() noexcept override { return {}; }

  bool CanSleep() noexcept override { return false; }
  void Sleep() noexcept override {}

  // The port cannot switch the device off yet (above), so it stays on.
  void SwitchOff() noexcept override {}

  ChargerReport Charger() noexcept {
    ChargerReport report;
    report.ok = ReadCharger(kChargerPart, report.part) && ReadCharger(kChargerStatus, report.status);
    return report;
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

Metalio4PlusPowerPort& Port() noexcept {
  static Metalio4PlusPowerPort instance;
  return instance;
}

}  // namespace

core::Power& Metalio4PlusPower() noexcept { return Port(); }

ChargerReport Metalio4PlusCharger() noexcept {
  (void)Port().Start();
  return Port().Charger();
}

const char* ChargerInputName(std::uint8_t status) noexcept {
  switch (unsigned{status} & kInputMask) {
    case 0:
      return "none";
    case 1:
      return "USB (SDP)";
    case 2:
      return "USB (CDP)";
    case 3:
      return "USB (DCP)";
    case 4:
      return "an unknown adapter";
    case 5:
      return "a nonstandard adapter";
    case kInputOtg:
      return "OTG";
    default:
      return "an adapter";
  }
}

const char* ChargerStateName(std::uint8_t status) noexcept {
  switch ((unsigned{status} >> kChargingShift) & kChargingMask) {
    case 0:
      return "not charging";
    case 1:
      return "charging at constant current";
    case 2:
      return "charging at constant voltage";
    default:
      return "topping off";
  }
}

}  // namespace bn::hw
