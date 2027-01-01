#pragma once

#include <esp_adc/adc_cali.h>
#include <esp_adc/adc_oneshot.h>

#include <optional>

#include "core/power.h"

// Pins that the chip's first analog converter (ADC1) reads, over its widest
// range of voltage.
//
// The converter rejects a reading while it makes another. So all pins share one
// converter, and ReadAnalogPin() holds a lock for each reading. On the X4,
// ESP-IDF's timer task reads the buttons, and the application's task reads the
// battery.

namespace bn::hw {

// Sets up a pin. The first call creates the converter. Call it only from the
// application's task. Returns false if creating the converter or setting up the
// pin fails twice. A later call tries again.
[[nodiscard]] bool StartAnalogPin(adc_channel_t channel) noexcept;

// Returns one reading of a pin that StartAnalogPin() has set up, or nothing if
// the converter fails. Any task may call it. If another task is reading, it
// waits for that reading to end.
[[nodiscard]] std::optional<int> ReadAnalogPin(adc_channel_t channel) noexcept;

// Measures the voltage at a pin. Only one task at a time may use an object.
class VoltagePin {
 public:
  // `fullScaleMv` is the nominal voltage of the converter's highest reading. The
  // object uses it only on a chip that has no calibration.
  constexpr VoltagePin(adc_channel_t channel, int fullScaleMv) noexcept
      : channel_(channel), fullScaleMv_(fullScaleMv) {}

  // Sets up the pin, as StartAnalogPin() does, and the chip's calibration. Call
  // the functions below only after it has returned true.
  [[nodiscard]] bool Start() noexcept;
  // Returns the voltage in millivolts, from one reading, or nothing if the
  // converter fails.
  [[nodiscard]] std::optional<int> Millivolts() noexcept;
  // Returns the voltage of a battery that a divider connects to the pin, as the
  // mean of many readings. The battery's voltage is `dividerThousandths`
  // thousandths of the pin's.
  [[nodiscard]] core::BatteryReading MeasureBattery(int dividerThousandths) noexcept;

 private:
  adc_channel_t channel_;
  int fullScaleMv_;
  adc_cali_handle_t calibration_ = nullptr;  // Null if the chip has none.
};

}  // namespace bn::hw
