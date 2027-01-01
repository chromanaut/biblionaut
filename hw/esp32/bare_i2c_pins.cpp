#include "esp32/bare_i2c_pins.h"

#include <driver/gpio.h>
#include <esp_rom_sys.h>
#include <hal/gpio_ll.h>
#include <soc/gpio_sig_map.h>
#include <soc/gpio_struct.h>

#include <cstdint>
#include <utility>

#include "parts/bare_i2c.h"

namespace bn::hw {

namespace {

// Half of a bit at 100 kHz, which every part on a 400 kHz bus accepts.
constexpr std::uint32_t kHalfBitUs = 5;

constexpr std::uint32_t Number(gpio_num_t pin) noexcept { return static_cast<std::uint32_t>(std::to_underlying(pin)); }

// Makes `pin` an open-drain output that the GPIO registers drive, with its
// input on. Releases the line before it disconnects the pin from the I2C unit,
// so that the line does not go low.
void Take(gpio_num_t pin) noexcept {
  const std::uint32_t number = Number(pin);
  gpio_ll_set_level(&GPIO, number, 1);
  gpio_ll_od_enable(&GPIO, number);
  gpio_ll_input_enable(&GPIO, number);
  gpio_ll_set_output_signal_matrix_source(&GPIO, number, SIG_GPIO_OUT_IDX, false);
  gpio_ll_set_output_enable_ctrl(&GPIO, static_cast<std::uint8_t>(number), false, false);
  gpio_ll_output_enable(&GPIO, number);
}

}  // namespace

BareI2cPins::BareI2cPins(gpio_num_t data, gpio_num_t clock) noexcept : data_(data), clock_(clock) {
  Take(data_);
  Take(clock_);
}

void BareI2cPins::SetData(bool high) noexcept { gpio_ll_set_level(&GPIO, Number(data_), high ? 1 : 0); }
void BareI2cPins::SetClock(bool high) noexcept { gpio_ll_set_level(&GPIO, Number(clock_), high ? 1 : 0); }
bool BareI2cPins::Data() noexcept { return gpio_ll_get_level(&GPIO, Number(data_)) != 0; }
bool BareI2cPins::Clock() noexcept { return gpio_ll_get_level(&GPIO, Number(clock_)) != 0; }
void BareI2cPins::HalfBit() noexcept { esp_rom_delay_us(kHalfBitUs); }

void FreeI2cPins(gpio_num_t data, gpio_num_t clock) noexcept {
  BareI2cPins pins(data, clock);
  BareI2c(pins).Free();
}

void LowerPinInCrash(gpio_num_t pin) noexcept { gpio_ll_set_level(&GPIO, Number(pin), 0); }

}  // namespace bn::hw
