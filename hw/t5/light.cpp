#include "t5/light.h"

#include <driver/gpio.h>
#include <driver/ledc.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>

#include "esp32/light_pwm.h"
#include "esp32/mutex.h"
#include "hw/light_level.h"

namespace bn::hw {

namespace {

constexpr gpio_num_t kPinLight = GPIO_NUM_11;
// The most that LilyGo's pin map allows (THIRD_PARTY.md).
constexpr std::uint32_t kLightHz = 1'000;
constexpr ledc_timer_bit_t kResolution = LEDC_TIMER_10_BIT;
constexpr std::uint32_t kFullDuty = (1U << 10U) - 1U;
constexpr std::array kOutputs = {LightPwm::Output{.channel = LEDC_CHANNEL_0, .pin = kPinLight}};

std::uint32_t DutyOf(std::uint16_t thousandths) noexcept {
  return (kFullDuty * std::min(thousandths, core::kLightWhole)) / core::kLightWhole;
}

// Whether StopT5Light() has stopped the light. Guarded by `mutex`. Another task
// may have read `started` just before StopT5Light() cleared it, and must not
// switch the light on again while the charger disconnects the battery.
bool stopped = false;

LightLevel level(core::kFirstLightLevel);
// Each change holds this mutex while it writes the duty and records the level,
// so that the two match.
Mutex mutex;
// Guarded by `mutex` once StartT5Light() has started it.
LightPwm pwm(kLightHz, kResolution, /*lowPowerPins=*/false, kOutputs);

// Call this with `mutex` locked.
bool Drive(std::uint16_t thousandths) noexcept {
  if (stopped) {
    return false;
  }
  return pwm.Drive(std::array{DutyOf(thousandths)});
}

// Whether StartT5Light() has succeeded and StopT5Light() has not run.
std::atomic<bool> started{false};

class Light final : public core::Light {
 public:
  std::uint16_t Level() noexcept override { return level.Level(); }
  void Set(std::uint16_t thousandths) noexcept override {
    if (started.load(std::memory_order_acquire)) {
      static_cast<void>(level.Set(thousandths, mutex, Drive));
    }
  }
  std::uint16_t Toggle() noexcept override {
    return started.load(std::memory_order_acquire) ? level.Toggle(mutex, Drive) : 0;
  }
  void SetToggleLevel(std::uint16_t thousandths) noexcept override {
    if (started.load(std::memory_order_acquire)) {
      level.SetToggleLevel(thousandths, mutex);
    }
  }
  // The light has one color, a warm one.
  bool HasWarmth() noexcept override { return false; }
  std::uint8_t Warmth() noexcept override { return 0; }
  void SetWarmth(std::uint8_t warmth) noexcept override { static_cast<void>(warmth); }
};

Light light;

}  // namespace

bool StartT5Light(std::uint16_t thousandths) noexcept {
  if (!pwm.Start() || !level.Set(thousandths, mutex, Drive)) {
    // Drive the pin low, so that the light is off without the PWM.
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
    (void)level.Set(0, mutex, [](std::uint16_t) {
      stopped = true;
      return pwm.Off();
    });
  }
}

}  // namespace bn::hw
