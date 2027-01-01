#pragma once

#include <driver/gpio.h>
#include <driver/ledc.h>

#include <cstdint>
#include <span>

// The PWM that dims the front light of the T5 and the Metalio E-Ink 4 Plus,
// from the chip's LED PWM unit (LEDC).
//
// The PWM continues during light sleep, so the chip can sleep while the light
// is on. Its timer uses the crystal as its clock, and ESP-IDF keeps the crystal
// on in every light sleep for as long as the timer exists. That costs power, so
// the timer exists only while the light is on.

namespace bn::hw {

class LightPwm {
 public:
  struct Output {
    ledc_channel_t channel;
    gpio_num_t pin;
  };

  // `outputs` must outlive this object. The PWM has `hz` periods a second, each
  // of 2 to the power of `resolution` steps. Set `lowPowerPins` if the pins are
  // in the low-power domain of an ESP32-S31. The chip can switch that domain
  // off in sleep, which would stop the PWM, so this class keeps the domain on
  // while the light is on.
  constexpr LightPwm(std::uint32_t hz, ledc_timer_bit_t resolution, bool lowPowerPins,
                     std::span<const Output> outputs) noexcept
      : outputs_(outputs), hz_(hz), resolution_(resolution), lowPowerPins_(lowPowerPins) {}

  // Sets up each output and keeps it low. Call it once, before the functions
  // below. Returns false if it could not set up the PWM.
  bool Start() noexcept;

  // Sets each output's duty, in steps, in the order of the outputs. Returns
  // false if it could not set every output. Any output may then be on, and the
  // PWM runs until Off() succeeds. Call this and Off() with the light's lock
  // held.
  bool Drive(std::span<const std::uint32_t> duties) noexcept;

  // Switches every output low, waits for two periods, and then stops the PWM.
  // Returns false if it could not switch an output off. The PWM then still
  // runs.
  bool Off() noexcept;

 private:
  // Returns the configuration that creates the timer, or that deletes it if
  // `deconfigure` is true.
  [[nodiscard]] ledc_timer_config_t Timer(bool deconfigure) const noexcept;
  bool StartTimer() noexcept;
  void StopTimer() noexcept;

  std::span<const Output> outputs_;
  std::uint32_t hz_;
  ledc_timer_bit_t resolution_;
  bool lowPowerPins_;
  bool running_ = false;
};

}  // namespace bn::hw
