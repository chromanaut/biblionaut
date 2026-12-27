#pragma once

#include <driver/gpio.h>
#include <driver/ledc.h>

#include <cstdint>
#include <span>

// The PWM that dims a front light, made by the chip's LED PWM unit. The lights
// of the T5 and the Metalio E-Ink 4 Plus use it.
//
// The PWM continues while the chip sleeps lightly, so the chip can sleep while
// the light is on. The PWM's clock is the crystal, which ESP-IDF then leaves
// on in every light sleep. That costs power, so the PWM's timer, for which
// ESP-IDF does so, exists only while the light is on.

namespace bn::hw {

class LightPwm {
 public:
  struct Output {
    ledc_channel_t channel;
    gpio_num_t pin;
  };

  // The PWM of each of `outputs`, which must outlive this object: `hz` periods
  // a second, each of 2 to the power of `resolution` steps. `lowPowerPins` is
  // whether the pins are among those that an ESP32-S31 holds as they are while
  // it sleeps with their power domain off, which would stop the PWM: that
  // domain then stays on while the light does.
  constexpr LightPwm(std::uint32_t hz, ledc_timer_bit_t resolution, bool lowPowerPins,
                     std::span<const Output> outputs) noexcept
      : outputs_(outputs), hz_(hz), resolution_(resolution), lowPowerPins_(lowPowerPins) {}

  // Sets up each output, at low. Call it once, before the calls below. Returns
  // false if the PWM could not be set up.
  bool Start() noexcept;

  // Gives each output its duty, in steps, in the order of the outputs. Returns
  // whether every one of them took it. If one did not, any output may be on,
  // and the PWM runs until Off() succeeds. Call this and Off() with the
  // light's lock held.
  bool Drive(std::span<const std::uint32_t> duties) noexcept;

  // Switches every output off, at low, and then stops the PWM. Waits for two
  // periods. Returns false if an output could not be switched off: the PWM
  // then still runs.
  bool Off() noexcept;

 private:
  // The timer as ESP-IDF sets it up, or, with `deconfigure`, gives it up.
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
