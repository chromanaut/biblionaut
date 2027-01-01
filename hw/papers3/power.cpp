#include "papers3/power.h"

#include <driver/gpio.h>
#include <esp_adc/adc_cali.h>
#include <esp_adc/adc_cali_scheme.h>
#include <esp_adc/adc_oneshot.h>
#include <esp_err.h>
#include <esp_rom_sys.h>
#include <esp_system.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <algorithm>
#include <climits>
#include <cstdint>
#include <utility>

#include "device_power.h"
#include "esp32/light_sleep.h"
#include "esp32/loop.h"
#include "hw/charge_end.h"
#include "hw/usb_supply.h"
#include "papers3/board.h"

// docs/papers3.md (Power, Light sleep while reading) describes the PaperS3's
// power.
//
// Each file keeps its own pins on in light sleep: papers3/board.cpp for the
// panel's power and the I2C bus, papers3/card_bus.cpp for the card, and this
// file for GPIO44.

namespace bn::hw {

namespace {

constexpr adc_channel_t kBattery = ADC_CHANNEL_2;    // GPIO 3, ADC1: half the battery's voltage.
constexpr adc_channel_t kUsbPower = ADC_CHANNEL_4;   // GPIO 5, ADC1: USB_DET.
constexpr gpio_num_t kPinPowerOff = GPIO_NUM_44;     // Pulses make the PMS150G switch the board off.
constexpr gpio_num_t kPinChargeStatus = GPIO_NUM_4;  // Low while the charger charges.
// The time for the card to finish its last write before the power goes off.
constexpr TickType_t kBeforeOff = pdMS_TO_TICKS(200);
// The count and the timing of the pulses, from M5Stack's M5Unified
// (THIRD_PARTY.md).
constexpr int kPulses = 5;
constexpr TickType_t kHalfPulse = pdMS_TO_TICKS(50);

// The chip's clock, which the port never lowers.
constexpr int kFullSpeedMhz = 240;

// The number of readings in one average of the battery's voltage.
constexpr int kReadings = 64;
// The number of readings in one average of USB_DET, which needs less precision.
constexpr int kUsbReadings = 8;
// The voltage of the converter's highest reading, on a chip that has no
// calibration. It is the nominal range at this attenuation.
constexpr int kNominalFullScaleMv = 3100;
constexpr int kFullReading = 4095;

// An estimate (docs/battery-calibration.md). It starts from a published curve
// of a battery at rest (THIRD_PARTY.md, FreeInk, for the batteries). The values
// are 15 mV lower than that curve, for the load of a device that is awake, and
// end at 3,400 mV. A full PaperS3 on USB power read 4,130 mV. The capacity is
// 97% of the rated 1,800 mAh.
constexpr core::BatteryModel kPaperS3Battery = {
    .capacityMah = 1750,
    .millivoltsAtTenths = {3400, 3645, 3720, 3755, 3775, 3805, 3855, 3905, 3965, 4045, 4130},
};
// The voltage of an empty battery in the model above. The T5 and the E-Ink 4
// Plus switch off at the same voltage.
constexpr std::uint16_t kSwitchOffUnderMv = 3400;
// The least voltage that a full battery reads on USB power. The charger starts
// again once the battery has fallen to 4.0 V (its datasheet).
constexpr std::uint16_t kFullMv = 4050;
// The shortest time between two measurements for ChargeDone(), which the power
// check calls at every turn of the loop.
constexpr std::uint64_t kLookAtChargeEveryUs = 1'000'000;

class PaperS3PowerPort final : public DevicePower {
 public:
  [[nodiscard]] bool Start() noexcept override {
    if (ready_) {
      return true;
    }
    if (!kPaperS3Board.Found()) {
      return false;  // On another board, these pins have other uses.
    }
    gpio_config_t pins = {};
    pins.pin_bit_mask = 1ULL << unsigned{std::to_underlying(kPinChargeStatus)};
    pins.mode = GPIO_MODE_INPUT;
    if (gpio_config(&pins) != ESP_OK) {
      return false;
    }

    for (int attempt = 0; attempt < 2 && !ready_; ++attempt) {
      ready_ = PrepareConverter();
    }
    if (!ready_) {
      return false;
    }
    adc_cali_curve_fitting_config_t calibration = {};
    calibration.unit_id = ADC_UNIT_1;
    calibration.chan = kBattery;  // On the ESP32-S3, one scheme serves every channel of a unit.
    calibration.atten = ADC_ATTEN_DB_12;
    calibration.bitwidth = ADC_BITWIDTH_DEFAULT;
    if (adc_cali_create_scheme_curve_fitting(&calibration, &calibration_) != ESP_OK) {
      calibration_ = nullptr;
    }
    return true;
  }

  [[nodiscard]] bool SetMode(core::PowerMode mode) noexcept override {
    if (!kPaperS3Board.Found()) {
      return mode == core::PowerMode::kAwake;
    }
    if (mode == core::PowerMode::kLightSleep) {
      // Pulses on this pin make the PMS150G switch the board off. The chip's
      // own pull-up holds the pin high, and light sleep would switch the
      // pull-up off and on again at every turn.
      KeepPinThroughSleep(kPinPowerOff);
    }
    // Refuses a lower clock, which nobody has tried on this board.
    return SetModeAtFullSpeed(mode, kFullSpeedMhz, sleeps_);
  }

  [[nodiscard]] core::BatteryReading Battery() noexcept override {
    core::BatteryReading result;
    if (!ready_) {
      return result;
    }
    std::int32_t sum = 0;
    int least = INT_MAX;
    int most = INT_MIN;
    int taken = 0;
    for (int i = 0; i < kReadings; ++i) {
      const int atPin = PinMillivolts(kBattery);
      if (atPin < 0) {
        continue;
      }
      const int battery = atPin * 2;  // The divider halves it.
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

  // The board has no gauge.
  [[nodiscard]] core::BatteryCurrent Current() noexcept override { return {}; }

  // The loop calls this several times a turn, so SupplyPoll limits how often
  // the port measures. If the converter fails, SupplyPoll keeps the last
  // result, so that the chip does not sleep while a computer is connected.
  [[nodiscard]] bool ExternalPower() noexcept override {
    return ready_ && supply_.Present(esp_timer_get_time(), [this] {
      const int mv = UsbDetectMillivolts();
      if (mv < 0) {
        return Supply::kUnknown;
      }
      return mv > kPaperS3UsbPresentMv ? Supply::kUsb : Supply::kBattery;
    });
  }

  // Before the port cuts the power, every reading must succeed and show no USB
  // power. An average could hide a cable that someone has just connected.
  [[nodiscard]] bool ConfirmOnBattery() noexcept override {
    if (!ready_ || Charging()) {
      return false;
    }
    for (int i = 0; i < kUsbReadings; ++i) {
      const int mv = PinMillivolts(kUsbPower);
      if (mv < 0 || mv > kPaperS3UsbPresentMv) {
        return false;
      }
    }
    return true;
  }

  [[nodiscard]] bool ChargeDone() noexcept override {
    const auto now = static_cast<std::uint64_t>(esp_timer_get_time());
    if (!ready_ || (lookedAtCharge_ && now - lookedAtChargeUs_ < kLookAtChargeEveryUs)) {
      return charge_.Done();
    }
    lookedAtCharge_ = true;
    lookedAtChargeUs_ = now;
    if (Charging() || !ExternalPower()) {
      return charge_.Update(false, 0, now);
    }
    const core::BatteryReading battery = Battery();
    return battery.ok ? charge_.Update(true, battery.millivolts, now) : charge_.Done();
  }
  [[nodiscard]] const core::BatteryModel* Model() noexcept override { return &kPaperS3Battery; }
  [[nodiscard]] std::uint16_t SwitchOffUnderMv() noexcept override { return kSwitchOffUnderMv; }

  [[nodiscard]] core::SleepStats Sleeping() noexcept override { return sleeps_.Stats(); }

  bool CanSleep() noexcept override { return kPaperS3Board.Found() && ready_; }

  // Sleep() restarts the processor if the board stays on, and that restart
  // would end a power check that has just tried to switch the board off. So
  // this function returns true only if a new check confirms battery power.
  [[nodiscard]] bool CanSleepAfterFailedShutdown() noexcept override { return CanSleep() && ConfirmOnBattery(); }

  void Sleep() noexcept override {
    if (!CanSleep()) {
      return;
    }
    SwitchOff();
    // The board is still powered, for example because USB power arrived during
    // the last refresh. The application has stopped, and the firmware cannot
    // read the power button, so only a restart makes the device usable again.
    esp_rom_printf("PaperS3: still powered after sleep request, restarting\n");
    esp_restart();
  }

  void SwitchOff() noexcept override {
    if (!kPaperS3Board.Found() || !ready_) {
      return;
    }
    vTaskDelay(kBeforeOff);
    if (!ConfirmOnBattery()) {
      return;
    }

    // Set the level high first, so that the output does not begin with a pulse.
    gpio_config_t pin = {};
    pin.pin_bit_mask = 1ULL << unsigned{std::to_underlying(kPinPowerOff)};
    pin.mode = GPIO_MODE_OUTPUT;
    if (gpio_set_level(kPinPowerOff, 1) != ESP_OK || gpio_config(&pin) != ESP_OK) {
      esp_rom_printf("PaperS3: cannot set up the power-off pin\n");
      return;
    }
    for (int pulse = 0; pulse < kPulses; ++pulse) {
      if (!ConfirmOnBattery() || gpio_set_level(kPinPowerOff, 0) != ESP_OK) {
        break;
      }
      vTaskDelay(kHalfPulse);
      if (gpio_set_level(kPinPowerOff, 1) != ESP_OK) {
        break;
      }
      vTaskDelay(kHalfPulse);
    }
    // The board is still powered, so release the line.
    (void)gpio_set_direction(kPinPowerOff, GPIO_MODE_INPUT);
    esp_rom_printf("PaperS3: still powered after the shutdown request\n");
  }

  bool Charging() const noexcept { return ready_ && gpio_get_level(kPinChargeStatus) == 0; }

  // Returns the average of a few readings of USB_DET in millivolts, or -1 if
  // all of them fail.
  int UsbDetectMillivolts() noexcept {
    if (!ready_) {
      return -1;
    }
    int sum = 0;
    int taken = 0;
    for (int i = 0; i < kUsbReadings; ++i) {
      const int atPin = PinMillivolts(kUsbPower);
      if (atPin >= 0) {
        sum += atPin;
        ++taken;
      }
    }
    return taken == 0 ? -1 : sum / taken;
  }

 private:
  // Sets up the converter and its two channels. If only a channel fails, the
  // next call keeps the converter.
  bool PrepareConverter() noexcept {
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
    return adc_oneshot_config_channel(adc_, kBattery, &channel) == ESP_OK &&
           adc_oneshot_config_channel(adc_, kUsbPower, &channel) == ESP_OK;
  }

  // Returns one reading of a channel's pin in millivolts, or -1 if the
  // converter fails.
  int PinMillivolts(adc_channel_t channel) noexcept {
    int raw = 0;
    if (adc_oneshot_read(adc_, channel, &raw) != ESP_OK) {
      return -1;
    }
    int atPin = 0;
    if (calibration_ == nullptr || adc_cali_raw_to_voltage(calibration_, raw, &atPin) != ESP_OK) {
      atPin = (raw * kNominalFullScaleMv) / kFullReading;
    }
    return atPin;
  }

  adc_oneshot_unit_handle_t adc_ = nullptr;
  adc_cali_handle_t calibration_ = nullptr;
  bool ready_ = false;
  LightSleepCount sleeps_;
  SupplyPoll supply_;
  ChargeEnd charge_{kFullMv};
  // Whether ChargeDone() has measured, and when it last did.
  bool lookedAtCharge_ = false;
  std::uint64_t lookedAtChargeUs_ = 0;
};

PaperS3PowerPort& Port() noexcept {
  static PaperS3PowerPort instance;
  return instance;
}

}  // namespace

core::Power& PaperS3Power() noexcept { return Port(); }

bool PaperS3Charging() noexcept { return Port().Charging(); }

int PaperS3UsbDetectMillivolts() noexcept { return Port().UsbDetectMillivolts(); }

}  // namespace bn::hw
