#include "papers3/power.h"

#include <driver/gpio.h>
#include <esp_adc/adc_cali.h>
#include <esp_adc/adc_cali_scheme.h>
#include <esp_adc/adc_oneshot.h>
#include <esp_err.h>
#include <esp_pm.h>
#include <esp_rom_sys.h>
#include <esp_system.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <sdkconfig.h>

#include <algorithm>
#include <climits>
#include <cstdint>
#include <utility>

#include "device_traits.h"
#include "esp32/light_sleep.h"
#include "esp32/loop.h"
#include "hw/charge_end.h"
#include "papers3/board.h"

// The PaperS3's power, as M5Stack's schematic for the board shows it
// (papers3/board.h).
//
// The battery's voltage reaches GPIO3 halved by two resistors of 22 kΩ. It
// is the voltage of MPWR_EN, the line on which the board's power
// microcontroller switches the main supply on, which carries the battery's
// voltage.
//
// USB power reaches GPIO5 (USB_DET) through a divider. The schematic shows
// two resistors of 5.1 kΩ, which would put 2.5 V on the pin, but the board
// puts far less there: about 0.29 V with USB power present and 0 V without,
// as measured on a PaperS3. M5Stack's pin map counts USB as present above
// 0.2 V. A digital read of the pin always returns low, so the port measures
// the pin's voltage with the converter and compares it with a threshold
// between the two.
//
// The charger, an LGS4056H, pulls GPIO4 low while it charges; a resistor
// pulls the pin high otherwise. So the charge is done once USB power is
// present, the charger no longer charges, and the battery reads close to the
// 4.2 V it is charged to (hw/charge_end.h).
//
// The board has no battery gauge, so the port reports no current, and the
// battery's level comes from its voltage alone (reader/battery_level.h).
//
// Between turns the chip sleeps lightly while the application is idle, if
// the application asks for it (SetMode()). Its pins keep their state in light
// sleep where something outside the chip depends on them: the panel's power
// and the I2C bus (papers3/board.cpp), the card (papers3/card_bus.cpp), and
// GPIO44 here.
//
// The PaperS3 sleeps by switching off on battery. Its button belongs to the
// PMS150G, which also accepts a power-off request on GPIO44.

namespace bn::hw {

namespace {

constexpr adc_channel_t kBattery = ADC_CHANNEL_2;    // GPIO 3, ADC1: half the battery's voltage.
constexpr adc_channel_t kUsbPower = ADC_CHANNEL_4;   // GPIO 5, ADC1: USB_DET.
constexpr gpio_num_t kPinPowerOff = GPIO_NUM_44;     // PMS150G power-off input.
constexpr gpio_num_t kPinChargeStatus = GPIO_NUM_4;  // Low while the charger charges.
// Give the card time to finish its last write before the power goes.
constexpr TickType_t kBeforeOff = pdMS_TO_TICKS(200);
// M5Stack's M5Unified gives the count and timing (THIRD_PARTY.md).
constexpr int kPulses = 5;
constexpr TickType_t kHalfPulse = pdMS_TO_TICKS(50);

// The chip's clock, which the port never lowers.
constexpr int kFullSpeedMhz = 240;

// The number of readings averaged into one voltage.
constexpr int kReadings = 64;
// The number of readings averaged into USB_DET's voltage, which only needs
// to tell USB power from none.
constexpr int kUsbReadings = 8;
// The voltage that the converter's full reading represents where the chip
// has no calibration of its own to apply: its nominal range at this
// setting.
constexpr int kNominalFullScaleMv = 3100;
constexpr int kFullReading = 4095;

// An estimate, not a measurement (docs/battery-calibration.md): a published
// curve of a battery at rest (THIRD_PARTY.md, FreeInk, for the batteries),
// 15 mV lower for the load of a device that is awake, down to 3,400 mV. A full
// PaperS3 on USB power read 4,130 mV. The capacity is 97% of the rated
// 1,800 mAh.
constexpr core::BatteryModel kPaperS3Battery = {
    .capacityMah = 1750,
    .millivoltsAtTenths = {3400, 3645, 3720, 3755, 3775, 3805, 3855, 3905, 3965, 4045, 4130},
};
// Where the model above puts an empty battery, and where the T5 and the
// E-Ink 4 Plus switch off.
constexpr std::uint16_t kSwitchOffUnderMv = 3400;
// The least that the full battery reads while USB power runs the device. The
// charger begins again once a full battery has fallen to 4.0 V (its
// datasheet).
constexpr std::uint16_t kFullMv = 4050;
// The power check asks whether the charge is done at every turn of the loop,
// but the port measures only this often.
constexpr std::uint64_t kLookAtChargeEveryUs = 1'000'000;
// The loop calls ExternalPower() several times a turn, but the port measures
// USB_DET only this often, so that a chip that sleeps between turns does not
// spend much of each turn on it.
constexpr std::uint64_t kLookAtUsbEveryUs = 250'000;

class PaperS3PowerPort final : public core::Power {
 public:
  [[nodiscard]] bool Start() noexcept override {
    if (ready_) {
      return true;
    }
    if (!kPaperS3Board.Found()) {
      return false;  // On another board these pins serve other purposes.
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
#if CONFIG_PM_ENABLE
    // Nobody has tried a lowered clock on this board.
    if (kPaperS3Board.Found() && mode != core::PowerMode::kLowClock) {
      esp_pm_config_t config = {};
      config.max_freq_mhz = kFullSpeedMhz;
      config.min_freq_mhz = kFullSpeedMhz;
      config.light_sleep_enable = mode == core::PowerMode::kLightSleep;
      if (config.light_sleep_enable) {
        // The PMS150G switches the board off at pulses on this pin. The chip's
        // own pull-up holds the pin high, and light sleep would switch the
        // pull-up off and on again at every turn.
        KeepPinThroughSleep(kPinPowerOff);
        sleeps_.Start();
      }
      return esp_pm_configure(&config) == ESP_OK;
    }
#endif
    return mode == core::PowerMode::kAwake;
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

  [[nodiscard]] bool ExternalPower() noexcept override {
    const auto now = static_cast<std::uint64_t>(esp_timer_get_time());
    if (ready_ && (!lookedAtUsb_ || now - lookedAtUsbUs_ >= kLookAtUsbEveryUs)) {
      lookedAtUsb_ = true;
      lookedAtUsbUs_ = now;
      external_ = UsbDetectMillivolts() > kPaperS3UsbPresentMv;
    }
    return external_;
  }

  // A mean is enough for the status report. To cut power, require every
  // sample to succeed and show no USB, even if a cable just arrived.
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
  [[nodiscard]] core::PowerControls Controls() const noexcept override { return SystemTraits().power; }

  // Sleep restarts the processor if USB keeps it powered. Avoid restarting
  // a power check that just tried to switch the board off.
  [[nodiscard]] bool CanSleepAfterFailedShutdown() noexcept override { return CanSleep() && ConfirmOnBattery(); }

  void Sleep() noexcept override {
    if (!CanSleep()) {
      return;
    }
    SwitchOff();
    // USB may have arrived during the last refresh. The reader has
    // stopped and cannot read the power button, so start it again.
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

    // Start high so enabling the output does not begin a pulse.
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
    // Still powered. Release the line even if the cable came back.
    (void)gpio_set_direction(kPinPowerOff, GPIO_MODE_INPUT);
    esp_rom_printf("PaperS3: still powered after the shutdown request\n");
  }

  bool Charging() const noexcept { return ready_ && gpio_get_level(kPinChargeStatus) == 0; }

  // USB_DET's voltage, averaged over a few readings, or -1 if the converter
  // cannot read it.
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
  // Reuse the unit if only the setup of one of its channels failed.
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

  // One reading of a channel's pin, in millivolts, or -1 if the converter
  // fails.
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
  // Whether USB power was present when the port last looked, and when that was.
  bool external_ = false;
  bool lookedAtUsb_ = false;
  std::uint64_t lookedAtUsbUs_ = 0;
  // Whether the charge is done, and when the port last looked.
  ChargeEnd charge_{kFullMv};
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
