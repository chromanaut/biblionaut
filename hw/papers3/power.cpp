#include "papers3/power.h"

#include <driver/gpio.h>
#include <esp_adc/adc_cali.h>
#include <esp_adc/adc_cali_scheme.h>
#include <esp_adc/adc_oneshot.h>
#include <esp_err.h>

#include <algorithm>
#include <climits>
#include <cstdint>
#include <utility>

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
// pulls the pin high otherwise.
//
// The board has no battery gauge, so the port reports no current.
//
// The PaperS3 stays awake and at full speed, and the firmware cannot read
// its button, which belongs to the power microcontroller. The port does not
// switch the device off yet: the board switches off on a pulse from GPIO44
// to the power microcontroller, which has not been tried.

namespace bn::hw {

namespace {

constexpr adc_channel_t kBattery = ADC_CHANNEL_2;    // GPIO 3, ADC1: half the battery's voltage.
constexpr adc_channel_t kUsbPower = ADC_CHANNEL_4;   // GPIO 5, ADC1: USB_DET.
constexpr gpio_num_t kPinChargeStatus = GPIO_NUM_4;  // Low while the charger charges.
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

class PaperS3PowerPort final : public core::Power {
 public:
  [[nodiscard]] bool Start() noexcept override {
    if (ready_) {
      return true;
    }
    if (!IsPaperS3()) {
      return false;  // On another board these pins serve other purposes.
    }
    gpio_config_t pins = {};
    pins.pin_bit_mask = 1ULL << unsigned{std::to_underlying(kPinChargeStatus)};
    pins.mode = GPIO_MODE_INPUT;
    gpio_config(&pins);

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

  [[nodiscard]] bool SetMode(core::PowerMode mode) noexcept override { return mode == core::PowerMode::kAwake; }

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

  [[nodiscard]] bool ExternalPower() noexcept override { return UsbDetectMillivolts() > kPaperS3UsbPresentMv; }

  // The charger's line shows only whether it charges, and without a gauge
  // the port has nothing to count the battery's charge with.
  [[nodiscard]] bool ChargeDone() noexcept override { return false; }
  [[nodiscard]] const core::BatteryModel* Model() noexcept override { return nullptr; }
  [[nodiscard]] std::uint16_t SwitchOffUnderMv() noexcept override { return 0; }

  [[nodiscard]] core::SleepStats Sleeping() noexcept override { return {}; }

  bool CanSleep() noexcept override { return false; }
  void Sleep() noexcept override {}

  // Not yet: see the top of this file.
  void SwitchOff() noexcept override {}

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
