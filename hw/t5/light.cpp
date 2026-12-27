#include "t5/light.h"

#include <driver/gpio.h>
#include <driver/ledc.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>

#include "esp32/light_pwm.h"
#include "hw/light_level.h"

namespace bn::hw {

namespace {

constexpr gpio_num_t kPinLight = GPIO_NUM_11;
constexpr std::uint32_t kLightHz = 1'000;
constexpr ledc_timer_bit_t kResolution = LEDC_TIMER_10_BIT;
constexpr std::uint32_t kFullDuty = (1U << 10U) - 1U;
constexpr std::array kOutputs = {LightPwm::Output{.channel = LEDC_CHANNEL_0, .pin = kPinLight}};

std::uint32_t DutyOf(std::uint16_t thousandths) noexcept {
  return (kFullDuty * std::min(thousandths, core::kLightWhole)) / core::kLightWhole;
}

// Under the light lock. A toggle that already passed the startup check
// must not turn the light back on while the charger disconnects the battery.
bool stopped = false;

// Each change holds this mutex while it writes the duty and records the level.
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

LightLevel level(core::kFirstLightLevel);
LightLock lock;
// Under the light lock, but for its start.
LightPwm pwm(kLightHz, kResolution, /*lowPowerPins=*/false, kOutputs);

// Under the light lock.
bool Drive(std::uint16_t thousandths) noexcept {
  if (stopped) {
    return false;
  }
  return pwm.Drive(std::array{DutyOf(thousandths)});
}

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
  std::uint16_t Toggle() noexcept override {
    return started.load(std::memory_order_acquire) ? level.Toggle(lock, Drive) : 0;
  }
  void SetToggleLevel(std::uint16_t thousandths) noexcept override {
    if (started.load(std::memory_order_acquire)) {
      level.SetToggleLevel(thousandths, lock);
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
  if (!lock.Make() || !pwm.Start() || !level.Set(thousandths, lock, Drive)) {
    // If the PWM cannot be set up, holds the pin low, with the light off.
    static_cast<void>(pwm.Off());
    gpio_set_level(kPinLight, 0);
    gpio_set_direction(kPinLight, GPIO_MODE_OUTPUT);
    return false;
  }
  started.store(true, std::memory_order_release);
  return true;
}

core::Light* T5Light() noexcept { return started.load(std::memory_order_acquire) ? &light : nullptr; }

void StopT5Light() noexcept {
  if (started.exchange(false, std::memory_order_acq_rel)) {
    (void)level.Set(0, lock, [](std::uint16_t) {
      stopped = true;
      return pwm.Off();
    });
  }
}

}  // namespace bn::hw
