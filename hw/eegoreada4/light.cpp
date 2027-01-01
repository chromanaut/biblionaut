#include "eegoreada4/light.h"

#include <driver/gpio.h>
#include <driver/i2c_master.h>
#include <esp_err.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>

#include "eegoreada4/board.h"
#include "eegoreada4/lm3630a.h"
#include "esp32/bring_up.h"
#include "esp32/loop.h"
#include "esp32/mutex.h"

namespace bn::hw {
namespace {

constexpr gpio_num_t kEnable = GPIO_NUM_12;

class Port final : public Lm3630a::Port {
 public:
  bool Start() noexcept {
    const auto bus = kEegoreadA4Board.Bus();
    if (bus == nullptr || gpio_set_level(kEnable, 0) != ESP_OK ||
        gpio_set_direction(kEnable, GPIO_MODE_INPUT_OUTPUT) != ESP_OK || gpio_hold_dis(kEnable) != ESP_OK ||
        !Enable(false)) {
      return false;
    }
    // While this line is high, the LM3630A keeps the light on, so the light
    // stays on through light sleep.
    KeepPinThroughSleep(kEnable);
    i2c_device_config_t config{};
    config.device_address = Lm3630a::kAddress;
    config.scl_speed_hz = 100'000;
    return i2c_master_bus_add_device(bus, &config, &device_) == ESP_OK;
  }

  bool Enable(bool high) noexcept override {
    return gpio_set_level(kEnable, high ? 1 : 0) == ESP_OK && (gpio_get_level(kEnable) != 0) == high;
  }

  bool Write(std::uint8_t reg, std::uint8_t value) noexcept override {
    const std::array bytes = {reg, value};
    return i2c_master_transmit(device_, bytes.data(), bytes.size(), kBoardI2cTimeoutMs) == ESP_OK;
  }

  bool Read(std::uint8_t reg, std::uint8_t& value) noexcept override {
    return i2c_master_transmit_receive(device_, &reg, 1, &value, 1, kBoardI2cTimeoutMs) == ESP_OK;
  }

  void Wait(unsigned ms) noexcept override { vTaskDelay(pdMS_TO_TICKS(ms) + 1); }

 private:
  i2c_master_dev_handle_t device_ = nullptr;
};

class Light final : public core::Light {
 public:
  bool Start() noexcept { return port_.Start() && driver_.Probe(); }

  std::uint16_t Level() noexcept override { return level_.load(std::memory_order_relaxed); }

  void Set(std::uint16_t value) noexcept override {
    const MutexLock lock(mutex_);
    Apply(std::min(value, core::kLightWhole));
  }

  std::uint16_t Toggle() noexcept override {
    const MutexLock lock(mutex_);
    Apply(Level() == 0 ? lastOn_ : 0);
    return Level();
  }

  void SetToggleLevel(std::uint16_t value) noexcept override {
    const MutexLock lock(mutex_);
    if (value != 0) {
      lastOn_ = std::min(value, core::kLightWhole);
    }
  }

  bool HasWarmth() noexcept override { return true; }
  std::uint8_t Warmth() noexcept override { return warmth_.load(std::memory_order_relaxed); }

  void SetWarmth(std::uint8_t value) noexcept override {
    const MutexLock lock(mutex_);
    warmth_.store(std::min(value, core::kWarmthMost), std::memory_order_relaxed);
    if (Level() != 0) {
      Apply(Level());
    }
  }

  void Park() noexcept {
    const MutexLock lock(mutex_);
    Apply(0);
    parked_ = true;
    gpio_hold_en(kEnable);
  }

 private:
  // Sets the light. After a fault, the driver has cut the light's power, so
  // Level() returns 0, and Toggle() restores the last level that worked. The
  // caller holds the mutex.
  void Apply(std::uint16_t value) noexcept {
    if (parked_) {
      return;
    }
    if (!driver_.Set(value, Warmth())) {
      value = 0;
    }
    level_.store(value, std::memory_order_relaxed);
    if (value != 0) {
      lastOn_ = value;
    }
  }

  Port port_;
  Lm3630a driver_{port_};
  Mutex mutex_;
  std::atomic<std::uint16_t> level_{0};
  std::atomic<std::uint8_t> warmth_{core::kWarmthMost / 2};
  std::uint16_t lastOn_ = core::kFirstLightLevel;
  bool parked_ = false;
};

Light light;
bool present = false;  // Written once, at startup, before other tasks read it.

}  // namespace

void StartEegoreadLight() noexcept { present = light.Start(); }

core::Light* EegoreadLight() noexcept { return present ? &light : nullptr; }

void ParkEegoreadLight() noexcept {
  if (present) {
    light.Park();
  }
}

}  // namespace bn::hw
