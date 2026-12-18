#include "t5/light.h"

#include <driver/gpio.h>
#include <driver/ledc.h>
#include <esp_err.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

#include <algorithm>
#include <atomic>
#include <cstdint>

#include "hw/light_level.h"

namespace bn::hw {

namespace {

constexpr gpio_num_t kPinLight = GPIO_NUM_11;
constexpr std::uint32_t kLightHz = 1'000;
constexpr ledc_timer_bit_t kResolution = LEDC_TIMER_10_BIT;
constexpr std::uint32_t kFullDuty = (1U << 10U) - 1U;
// The level at which the key turns the light on, if nothing has set it above
// zero.
constexpr std::uint16_t kFirstOn = 20;

std::uint32_t DutyOf(std::uint16_t thousandths) noexcept {
  return (kFullDuty * std::min(thousandths, core::kLightWhole)) / core::kLightWhole;
}

// Under the light lock. A toggle that already passed the startup check
// must not turn the light back on while the charger disconnects the battery.
bool stopped = false;

bool Drive(std::uint16_t thousandths) noexcept {
  if (stopped) {
    return false;
  }
  return ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, DutyOf(thousandths)) == ESP_OK &&
         ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0) == ESP_OK;
}

// The mutex that every change to the light holds. Neither task that changes
// the light is an interrupt, and each holds the mutex only while it writes
// the PWM's duty.
class LightLock {
 public:
  bool Make() noexcept {
    handle_ = xSemaphoreCreateMutexStatic(&buffer_);
    return handle_ != nullptr;
  }
  void Lock() noexcept { static_cast<void>(xSemaphoreTake(handle_, portMAX_DELAY)); }
  void Unlock() noexcept { static_cast<void>(xSemaphoreGive(handle_)); }

 private:
  StaticSemaphore_t buffer_{};
  SemaphoreHandle_t handle_ = nullptr;
};

LightLevel level(kFirstOn);
LightLock lock;
// Set at startup and cleared when the power port stops the light.
std::atomic<bool> started{false};

class Light final : public core::Light {
 public:
  std::uint16_t Level() noexcept override { return level.Level(); }
  void Set(std::uint16_t thousandths) noexcept override {
    if (started.load(std::memory_order_acquire)) {
      static_cast<void>(level.Set(thousandths, lock, Drive));
    }
  }
  // The T5's light is warm only.
  bool HasWarmth() noexcept override { return false; }
  std::uint8_t Warmth() noexcept override { return 0; }
  void SetWarmth(std::uint8_t warmth) noexcept override { static_cast<void>(warmth); }
};

Light light;

}  // namespace

bool StartT5Light(std::uint16_t thousandths) noexcept {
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
  channel.duty = 0;
  channel.hpoint = 0;
  if (!lock.Make() || ledc_timer_config(&timer) != ESP_OK || ledc_channel_config(&channel) != ESP_OK ||
      !level.Set(thousandths, lock, Drive)) {
    // If the PWM cannot be set up, holds the pin low, with the light off.
    gpio_set_level(kPinLight, 0);
    gpio_set_direction(kPinLight, GPIO_MODE_OUTPUT);
    return false;
  }
  started.store(true, std::memory_order_release);
  return true;
}

core::Light* T5Light() noexcept { return started.load(std::memory_order_acquire) ? &light : nullptr; }

std::uint16_t ToggleT5Light() noexcept {
  if (!started.load(std::memory_order_acquire)) {
    return 0;
  }
  return level.Toggle(lock, Drive);
}

void StopT5Light() noexcept {
  if (started.exchange(false, std::memory_order_acq_rel)) {
    (void)level.Set(0, lock, [](std::uint16_t) {
      stopped = true;
      return ledc_stop(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, 0) == ESP_OK;
    });
  }
}

}  // namespace bn::hw
