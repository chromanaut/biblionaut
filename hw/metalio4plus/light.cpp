#include "metalio4plus/light.h"

#include <driver/gpio.h>
#include <driver/ledc.h>
#include <esp_err.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>

#include "hw/light_level.h"
#include "hw/light_mix.h"
#include "metalio4plus/board.h"

namespace bn::hw {

namespace {

constexpr gpio_num_t kPinCool = GPIO_NUM_6;
constexpr gpio_num_t kPinWarm = GPIO_NUM_7;
constexpr std::array kPins = {kPinCool, kPinWarm};
constexpr ledc_channel_t kChannelCool = LEDC_CHANNEL_0;
constexpr ledc_channel_t kChannelWarm = LEDC_CHANNEL_1;
// Metalio's firmware dims the light at 20 kHz, above what an ear hears. At
// that rate, the LED PWM unit's 80 MHz clock gives a period of 2,048 steps.
constexpr std::uint32_t kLightHz = 20'000;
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
// Read without the lock, and changed under it.
std::atomic<std::uint8_t> warmth{core::kWarmthMost / 2};
// Set once at start, before anything changes the light, and cleared when the
// pins are held low for sleep.
std::atomic<bool> started{false};

bool DriveChannel(ledc_channel_t channel, std::uint32_t duty) noexcept {
  return ledc_set_duty(LEDC_LOW_SPEED_MODE, channel, duty) == ESP_OK &&
         ledc_update_duty(LEDC_LOW_SPEED_MODE, channel) == ESP_OK;
}

// Sets both colors to `thousandths` at the warmth that the light has. Call
// it with the lock held.
bool Drive(std::uint16_t thousandths) noexcept {
  const LightDuties duties = MixLight(thousandths, warmth.load(std::memory_order_relaxed), kFullDuty);
  // Both colors, even if the first fails.
  const bool cool = DriveChannel(kChannelCool, duties.cool);
  const bool warm = DriveChannel(kChannelWarm, duties.warm);
  return cool && warm;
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

bool StartMetalio4PlusLight() noexcept {
  // On another board these pins serve other purposes.
  if (!kMetalio4PlusBoard.Found()) {
    return false;
  }
  // The pins may still be held from the sleep that this start wakes from.
  for (const gpio_num_t pin : kPins) {
    gpio_hold_dis(pin);
  }
  ledc_timer_config_t timer = {};
  timer.speed_mode = LEDC_LOW_SPEED_MODE;
  timer.duty_resolution = kResolution;
  timer.timer_num = LEDC_TIMER_0;
  timer.freq_hz = kLightHz;
  // The 80 MHz clock: the crystal's 40 MHz is too slow for 2,048 steps at
  // 20 kHz.
  timer.clk_cfg = LEDC_USE_PLL_DIV_CLK;
  bool ready = lock.Make() && ledc_timer_config(&timer) == ESP_OK;
  for (std::size_t color = 0; color < kPins.size() && ready; ++color) {
    ledc_channel_config_t channel = {};
    channel.gpio_num = kPins[color];
    channel.speed_mode = LEDC_LOW_SPEED_MODE;
    channel.channel = color == 0 ? kChannelCool : kChannelWarm;
    channel.timer_sel = LEDC_TIMER_0;
    channel.duty = 0;
    channel.hpoint = 0;
    ready = ledc_channel_config(&channel) == ESP_OK;
  }
  if (!ready) {
    // If the PWM cannot be set up, the light stays off.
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
    // Stops both PWMs at low. The level stays recorded: the device wakes with
    // a restart, after which the screen sets the light again.
    lock.Lock();
    static_cast<void>(ledc_stop(LEDC_LOW_SPEED_MODE, kChannelCool, 0));
    static_cast<void>(ledc_stop(LEDC_LOW_SPEED_MODE, kChannelWarm, 0));
    lock.Unlock();
  }
  HoldPinsLow();
}

}  // namespace bn::hw
