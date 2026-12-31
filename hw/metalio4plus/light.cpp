#include "metalio4plus/light.h"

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
#include "hw/light_mix.h"
#include "metalio4plus/board.h"

namespace bn::hw {

namespace {

constexpr gpio_num_t kPinCool = GPIO_NUM_6;
constexpr gpio_num_t kPinWarm = GPIO_NUM_7;
constexpr std::array kPins = {kPinCool, kPinWarm};
constexpr std::array kOutputs = {LightPwm::Output{.channel = LEDC_CHANNEL_0, .pin = kPinCool},
                                 LightPwm::Output{.channel = LEDC_CHANNEL_1, .pin = kPinWarm}};
// Metalio's firmware dims the light at 20 kHz, above what an ear hears, from
// an 80 MHz clock that stops while the chip sleeps. The crystal's 40 MHz does
// not, and gives a period of the same 2,048 steps at no more than this rate.
constexpr std::uint32_t kLightHz = 19'531;
constexpr ledc_timer_bit_t kResolution = LEDC_TIMER_11_BIT;
constexpr std::uint32_t kPeriod = 2048;
// The duty at the light's full current: a tenth of the period, rounded
// down, the most that Metalio's firmware gives either color.
constexpr std::uint32_t kFullDuty = kPeriod / 10;

// The mutex that every change to the light holds, only while it writes the
// PWM's duties. No interrupt changes the light.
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
LightPwm pwm(kLightHz, kResolution, /*lowPowerPins=*/true, kOutputs);
// Read without the lock, and changed under it.
std::atomic<std::uint8_t> warmth{core::kWarmthMost / 2};
// Set once at start, before anything changes the light, and cleared when the
// pins are held low for sleep.
std::atomic<bool> started{false};

// Sets both colors to `thousandths` at the warmth that the light has. Call
// it with the lock held.
bool Drive(std::uint16_t thousandths) noexcept {
  const LightDuties duties = MixLight(thousandths, warmth.load(std::memory_order_relaxed), kFullDuty);
  return pwm.Drive(std::array{duties.cool, duties.warm});
}

void HoldPinsLow() noexcept {
  // Each pin becomes an ordinary output, which takes it from the PWM, at low
  // before it drives.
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
  bool HasWarmth() noexcept override { return true; }
  std::uint8_t Warmth() noexcept override { return warmth.load(std::memory_order_relaxed); }
  void SetWarmth(std::uint8_t value) noexcept override {
    if (!started.load(std::memory_order_acquire)) {
      return;
    }
    lock.Lock();
    warmth.store(std::min(value, core::kWarmthMost), std::memory_order_relaxed);
    // Every change to the level holds the lock, so the level read here is
    // the one that the light is at.
    static_cast<void>(Drive(level.Level()));
    lock.Unlock();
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
  if (!fitted || !lock.Make() || !pwm.Start()) {
    // With no light, or no PWM to dim it, the drivers stay off.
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
    // Stops the PWM, which would keep the crystal on in the device's sleep. The
    // level stays recorded: the device wakes with a restart, after which the
    // screen sets the light again.
    lock.Lock();
    static_cast<void>(pwm.Off());
    HoldPinsLow();
    lock.Unlock();
    return;
  }
  HoldPinsLow();
}

}  // namespace bn::hw
