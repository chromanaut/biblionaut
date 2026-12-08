#include "t5/light.h"

#include <driver/gpio.h>
#include <driver/ledc.h>
#include <esp_err.h>

#include <algorithm>
#include <atomic>
#include <cstdint>

namespace bn::hw {

namespace {

constexpr gpio_num_t kPinLight = GPIO_NUM_11;
constexpr std::uint32_t kLightHz = 1'000;
constexpr ledc_timer_bit_t kResolution = LEDC_TIMER_10_BIT;
constexpr std::uint32_t kFullDuty = (1U << 10U) - 1U;
constexpr std::uint16_t kWhole = 1'000;
// The level at which the key turns the light on, if nothing has set it above
// zero.
constexpr std::uint16_t kFirstOn = 20;

// Set once at start, before the task that changes the light runs.
std::atomic<bool> started{false};
std::atomic<std::uint16_t> current{0};
std::atomic<std::uint16_t> lastOn{kFirstOn};

std::uint32_t DutyOf(std::uint16_t thousandths) noexcept {
  return (kFullDuty * std::min(thousandths, kWhole)) / kWhole;
}

}  // namespace

bool StartT5Light(std::uint16_t thousandths) noexcept {
  thousandths = std::min(thousandths, kWhole);
  ledc_timer_config_t timer = {};
  timer.speed_mode = LEDC_LOW_SPEED_MODE;
  timer.duty_resolution = kResolution;
  timer.timer_num = LEDC_TIMER_0;
  timer.freq_hz = kLightHz;
  timer.clk_cfg = LEDC_AUTO_CLK;
  ledc_channel_config_t channel = {};
  channel.gpio_num = kPinLight;
  channel.speed_mode = LEDC_LOW_SPEED_MODE;
  channel.channel = LEDC_CHANNEL_0;
  channel.timer_sel = LEDC_TIMER_0;
  channel.duty = DutyOf(thousandths);
  channel.hpoint = 0;
  if (ledc_timer_config(&timer) != ESP_OK || ledc_channel_config(&channel) != ESP_OK) {
    // If the PWM cannot be set up, holds the pin low, with the light off.
    gpio_set_level(kPinLight, 0);
    gpio_set_direction(kPinLight, GPIO_MODE_OUTPUT);
    return false;
  }
  current.store(thousandths, std::memory_order_relaxed);
  if (thousandths > 0) {
    lastOn.store(thousandths, std::memory_order_relaxed);
  }
  started.store(true, std::memory_order_release);
  return true;
}

void SetT5Light(std::uint16_t thousandths) noexcept {
  if (!started.load(std::memory_order_acquire)) {
    return;
  }
  thousandths = std::min(thousandths, kWhole);
  if (ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, DutyOf(thousandths)) == ESP_OK &&
      ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0) == ESP_OK) {
    current.store(thousandths, std::memory_order_relaxed);
    if (thousandths > 0) {
      lastOn.store(thousandths, std::memory_order_relaxed);
    }
  }
}

std::uint16_t ToggleT5Light() noexcept {
  SetT5Light(current.load(std::memory_order_relaxed) > 0 ? 0 : lastOn.load(std::memory_order_relaxed));
  return current.load(std::memory_order_relaxed);
}

}  // namespace bn::hw
