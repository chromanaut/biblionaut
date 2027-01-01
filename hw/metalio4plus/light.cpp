#include "metalio4plus/light.h"

#include <driver/gpio.h>
#include <driver/ledc.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>

#include "esp32/light_pwm.h"
#include "esp32/mutex.h"
#include "hw/light_level.h"
#include "hw/light_mix.h"
#include "metalio4plus/board.h"

namespace bn::hw {

namespace {

constexpr gpio_num_t kPinCool = GPIO_NUM_6;
constexpr gpio_num_t kPinWarm = GPIO_NUM_7;
constexpr std::array kPins = {kPinCool, kPinWarm};
constexpr std::array kOutputs = {LightPwm::Output{.channel = LEDC_CHANNEL_0, .pin = kPinCool},
                                 LightPwm::Output{.channel = LEDC_CHANNEL_1, .pin = kPinWarm}};
// The PWM's clock is the 40 MHz crystal, which can keep running in light sleep,
// unlike the 80 MHz clock that Metalio's firmware uses. This is the highest
// rate at which the crystal gives a period of 2,048 steps. Metalio's firmware
// has as many steps, at 20 kHz.
constexpr std::uint32_t kLightHz = 19'531;
constexpr ledc_timer_bit_t kResolution = LEDC_TIMER_11_BIT;
constexpr std::uint32_t kPeriod = 2048;
// The duty at the light's full current: a tenth of the period, which is the
// most that Metalio's firmware gives either color. Do not raise it, because the
// LED drivers' current is not known.
constexpr std::uint32_t kFullDuty = kPeriod / 10;

LightLevel level(core::kFirstLightLevel);
// Each change holds this mutex while it writes the duties and records the
// level or the warmth.
Mutex mutex;
// Guarded by `mutex` once StartMetalio4PlusLight() has started it.
LightPwm pwm(kLightHz, kResolution, /*lowPowerPins=*/true, kOutputs);
// A task locks `mutex` to change this, but not to read it.
std::atomic<std::uint8_t> warmth{core::kWarmthMost / 2};
// Whether the light has started. StartMetalio4PlusLight() sets it before
// anything changes the light, and HoldMetalio4PlusLightLow() clears it before
// it holds the pins low.
std::atomic<bool> started{false};

// Sets both colors to `thousandths` of the full current, at the light's warmth.
// Call this with `mutex` locked.
bool Drive(std::uint16_t thousandths) noexcept {
  const LightDuties duties = MixLight(thousandths, warmth.load(std::memory_order_relaxed), kFullDuty);
  return pwm.Drive(std::array{duties.cool, duties.warm});
}

void HoldPinsLow() noexcept {
  // Each pin becomes an ordinary output, which disconnects it from the PWM. Set
  // it low before it drives.
  for (const gpio_num_t pin : kPins) {
    gpio_set_level(pin, 0);
    gpio_set_direction(pin, GPIO_MODE_OUTPUT);
    gpio_set_level(pin, 0);
    gpio_hold_en(pin);
  }
}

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
  bool HasWarmth() noexcept override { return true; }
  std::uint8_t Warmth() noexcept override { return warmth.load(std::memory_order_relaxed); }
  void SetWarmth(std::uint8_t value) noexcept override {
    if (!started.load(std::memory_order_acquire)) {
      return;
    }
    const MutexLock lock(mutex);
    warmth.store(std::min(value, core::kWarmthMost), std::memory_order_relaxed);
    // Every change to the level holds `mutex`, so this reads the light's
    // current level.
    static_cast<void>(Drive(level.Level()));
  }
};

Light light;

}  // namespace

bool StartMetalio4PlusLight(bool fitted) noexcept {
  // On another board these pins serve other purposes.
  if (!kMetalio4PlusBoard.Found()) {
    return false;
  }
  // The pins may still be held from the sleep that this start wakes from.
  for (const gpio_num_t pin : kPins) {
    gpio_hold_dis(pin);
  }
  if (!fitted || !pwm.Start()) {
    // Keep the LED drivers off.
    HoldPinsLow();
    return false;
  }
  started.store(true, std::memory_order_release);
  return true;
}

core::Light* Metalio4PlusLight() noexcept { return started.load(std::memory_order_acquire) ? &light : nullptr; }

void HoldMetalio4PlusLightLow() noexcept {
  if (!kMetalio4PlusBoard.Found()) {
    return;
  }
  if (started.exchange(false, std::memory_order_acq_rel)) {
    // Stop the PWM, which would keep the crystal on in the device's sleep. The
    // device wakes with a restart, and a screen then sets the light again.
    const MutexLock lock(mutex);
    static_cast<void>(pwm.Off());
    HoldPinsLow();
    return;
  }
  HoldPinsLow();
}

}  // namespace bn::hw
