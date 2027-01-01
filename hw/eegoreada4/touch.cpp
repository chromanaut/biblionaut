#include "eegoreada4/touch.h"

#include <driver/gpio.h>
#include <driver/i2c_master.h>
#include <esp_err.h>
#include <esp_pm.h>
#include <esp_sleep.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <optional>
#include <span>
#include <utility>

#include "core/input.h"
#include "core/metrics.h"
#include "eegoreada4/board.h"
#include "eegoreada4/gslx680.h"
#include "eegoreada4/light.h"
#include "esp32/bring_up.h"
#include "esp32/loop.h"

namespace bn::hw {

// The controller's program, which the build embeds in the application image
// (app/firmware/gslx680.cmake).
extern "C" const std::uint8_t kGslx680Program[Gslx680::kProgramBytes];

namespace {

constexpr gpio_num_t kReset = GPIO_NUM_3;
constexpr gpio_num_t kInterrupt = GPIO_NUM_9;
constexpr TickType_t kCheckRelease = pdMS_TO_TICKS(30);
core::Counter failures{"touch_failed"};
std::atomic<bool> parking{false};

// The storage of the semaphore that wakes the touch task. The semaphore is
// binary, because the task can read only the latest scan, however many edges
// came. The storage is static, so that the semaphore stays valid if the touch
// task ends while the other core handles an interrupt.
StaticSemaphore_t storage{};
std::atomic<SemaphoreHandle_t> pending{nullptr};

void OnReport(void* context) noexcept {
  BaseType_t wake = pdFALSE;
  xSemaphoreGiveFromISR(static_cast<SemaphoreHandle_t>(context), &wake);
  if (wake == pdTRUE) {
    portYIELD_FROM_ISR();
  }
}

// Whether the controller has woken the chip since the last call to
// ReadTouchThatWokeTheChip().
//
// During light sleep, the chip detects no edge, and only a level can wake it.
// So the interrupt pin wakes the chip by its high level during a sleep, and
// interrupts at its rising edge otherwise (docs/eegoreada4.md, Waking on a
// touch).
//
// ESP-IDF calls the two functions below around each light sleep, in the idle
// task (esp_pm_light_sleep_register_cbs()). They must not give the semaphore,
// because that could deadlock. The idle task holds the scheduler's lock for the
// whole sleep, and OnReport() on the other core can wait for that lock while it
// holds the semaphore's.
std::atomic<bool> wokeChip{false};

esp_err_t BeforeSleep(std::int64_t /*expectedUs*/, void* /*context*/) noexcept {
  if (pending.load() != nullptr) {
    (void)gpio_wakeup_enable(kInterrupt, GPIO_INTR_HIGH_LEVEL);
  }
  return ESP_OK;
}

esp_err_t AfterSleep(std::int64_t /*sleptUs*/, void* /*context*/) noexcept {
  if (pending.load() == nullptr) {
    return ESP_OK;
  }
  (void)gpio_wakeup_disable(kInterrupt);
  (void)gpio_set_intr_type(kInterrupt, GPIO_INTR_POSEDGE);
  // Check the cause of the wake, because the pulse that woke the chip may be
  // over. Also check the pin, because a pulse that began while the chip woke
  // caused no interrupt.
  constexpr std::uint32_t kByPin = 1U << unsigned{std::to_underlying(ESP_SLEEP_WAKEUP_GPIO)};
  if ((esp_sleep_get_wakeup_causes() & kByPin) != 0 || gpio_get_level(kInterrupt) != 0) {
    wokeChip.store(true);
  }
  return ESP_OK;
}

bool WakeChipOnTouch() noexcept {
  esp_pm_sleep_cbs_register_config_t callbacks = {};
  callbacks.enter_cb = &BeforeSleep;
  callbacks.exit_cb = &AfterSleep;
  return esp_pm_light_sleep_register_cbs(&callbacks) == ESP_OK && esp_sleep_enable_gpio_wakeup() == ESP_OK;
}

}  // namespace

void ReadTouchThatWokeTheChip() noexcept {
  if (wokeChip.exchange(false)) {
    if (auto ready = pending.load()) {
      xSemaphoreGive(ready);
    }
  }
}

void TouchUnavailable() noexcept { failures.Add(); }

void ParkEegoreadTouch() noexcept {
  parking.store(true);
  if (auto ready = pending.load()) {
    xSemaphoreGive(ready);
  }
}

bool EegoreadTouch::Reset() noexcept {
  if (gpio_set_level(kReset, 0) != ESP_OK || gpio_set_direction(kReset, GPIO_MODE_OUTPUT) != ESP_OK ||
      gpio_hold_dis(kReset) != ESP_OK) {
    return false;
  }
  // A reset erases the program, so the line must not float in light sleep.
  KeepPinThroughSleep(kReset);
  Wait(20);
  if (parking.load() || gpio_set_level(kReset, 1) != ESP_OK) {
    return false;
  }
  Wait(50);
  return true;
}

void EegoreadTouch::Wait(unsigned ms) noexcept {
  vTaskDelay(pdMS_TO_TICKS(ms) + 1);  // One more, because the first tick can come immediately.
}

bool EegoreadTouch::Write(std::uint8_t reg, std::span<const std::uint8_t> data) noexcept {
  std::array<std::uint8_t, 65> packet{};
  if (parking.load() || data.size() >= packet.size()) {
    return false;
  }
  packet[0] = reg;
  std::ranges::copy(data, packet.begin() + 1);
  if (i2c_master_transmit(device_, packet.data(), data.size() + 1, kBoardI2cTimeoutMs) != ESP_OK) {
    return false;
  }
  // A half page occupies the bus for about 6 ms. Let a lower-priority task read
  // the gauge or the clock before the next transfer.
  if (data.size() == 64) {
    vTaskDelay(1);
  }
  return true;
}

bool EegoreadTouch::Read(std::uint8_t reg, std::span<std::uint8_t> data) noexcept {
  return !parking.load() &&
         i2c_master_transmit_receive(device_, &reg, 1, data.data(), data.size(), kBoardI2cTimeoutMs) == ESP_OK;
}

bool EegoreadTouch::Start() noexcept {
  auto bus = kEegoreadA4Board.Bus();
  i2c_device_config_t config{};
  config.device_address = kEegoreadTouchAddress;
  config.scl_speed_hz = 100'000;  // The speed at which gslx680-lab tested the program.
  if (!bus || parking.load() || i2c_master_bus_add_device(bus, &config, &device_) != ESP_OK ||
      !controller_.Start(*this, kGslx680Program, EegoreadLight() != nullptr)) {
    return false;
  }

  const auto ready = xSemaphoreCreateBinaryStatic(&storage);
  const auto service = gpio_install_isr_service(0);  // The display also uses this service.
  if (!ready || (service != ESP_OK && service != ESP_ERR_INVALID_STATE) ||
      gpio_set_direction(kInterrupt, GPIO_MODE_INPUT) != ESP_OK || gpio_hold_dis(kInterrupt) != ESP_OK ||
      gpio_set_intr_type(kInterrupt, GPIO_INTR_POSEDGE) != ESP_OK ||
      gpio_isr_handler_add(kInterrupt, &OnReport, ready) != ESP_OK) {
    return false;
  }
  attached_ = true;
  pending.store(ready);
  return WakeChipOnTouch();
}

bool EegoreadTouch::Stopped() const noexcept { return parking.load() || controller_.Failed(); }

std::optional<core::InputEvent> EegoreadTouch::Next() noexcept {
  xSemaphoreTake(pending.load(), controller_.Active() ? kCheckRelease : portMAX_DELAY);
  if (parking.load()) {
    return std::nullopt;
  }
  return controller_.Read(*this, static_cast<std::uint64_t>(esp_timer_get_time()));
}

void EegoreadTouch::Stop() noexcept {
  if (attached_) {
    gpio_isr_handler_remove(kInterrupt);
    pending.store(nullptr);
  }
  if (device_) {
    gpio_set_level(kReset, 0);
    i2c_master_bus_rm_device(device_);
  }
  if (!parking.load()) {
    TouchUnavailable();
  }
}

}  // namespace bn::hw
