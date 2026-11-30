#include "esp32c3/loop.h"

#include <esp_err.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <sdkconfig.h>

#include <atomic>

#include "hw/platform.h"

namespace bn::hw {

namespace {

// How long the loop waits for its next turn when the application has work
// in hand.
constexpr TickType_t kBusyTicks = pdMS_TO_TICKS(10);

// And when it has none. A chip that can sleep does so only if nothing is
// due for longer than CONFIG_FREERTOS_IDLE_TIME_BEFORE_SLEEP ticks, which
// sdkconfig.power sets to the least there is, two: three is the shortest
// wait that is always longer. A firmware that cannot sleep has nothing to
// gain by waiting longer, and comes round as it always did.
#if CONFIG_PM_ENABLE
constexpr TickType_t kIdleTicks = pdMS_TO_TICKS(30);
#else
constexpr TickType_t kIdleTicks = kBusyTicks;
#endif

// The task that waits in WaitForTurn(): null until it first does.
std::atomic<TaskHandle_t> loopTask{nullptr};

}  // namespace

AwakeHold::AwakeHold(const char* name) noexcept {
  // Both fail in a firmware built without power management, and the hold
  // is then nothing.
  if (esp_pm_lock_create(ESP_PM_CPU_FREQ_MAX, 0, name, &speed_) != ESP_OK) {
    speed_ = nullptr;
  }
  if (esp_pm_lock_create(ESP_PM_NO_LIGHT_SLEEP, 0, name, &awake_) != ESP_OK) {
    awake_ = nullptr;
  }
}

void AwakeHold::Hold() noexcept {
  if (held_) {
    return;
  }
  held_ = true;
  if (speed_ != nullptr) {
    esp_pm_lock_acquire(speed_);
  }
  if (awake_ != nullptr) {
    esp_pm_lock_acquire(awake_);
  }
}

void AwakeHold::Release() noexcept {
  if (!held_) {
    return;
  }
  held_ = false;
  if (awake_ != nullptr) {
    esp_pm_lock_release(awake_);
  }
  if (speed_ != nullptr) {
    esp_pm_lock_release(speed_);
  }
}

void KeepPinThroughSleep(gpio_num_t pin) noexcept { (void)gpio_sleep_sel_dis(pin); }

void WaitForTurn(bool idle) noexcept {
  static AwakeHold working("loop");
  if (loopTask.load(std::memory_order_relaxed) == nullptr) {
    loopTask.store(xTaskGetCurrentTaskHandle(), std::memory_order_relaxed);
  }
  // With work in hand the chip stays awake and at full speed between
  // turns as well as in them; with none, it does whatever its power mode
  // says.
  if (idle) {
    working.Release();
  } else {
    working.Hold();
  }
  (void)ulTaskNotifyTake(pdTRUE, idle ? kIdleTicks : kBusyTicks);
}

void WakeLoop() noexcept {
  if (TaskHandle_t task = loopTask.load(std::memory_order_relaxed); task != nullptr) {
    xTaskNotifyGive(task);
  }
}

void WakeLoopFromIsr() noexcept {
  TaskHandle_t task = loopTask.load(std::memory_order_relaxed);
  if (task == nullptr) {
    return;
  }
  BaseType_t higherPriorityTaskWoken = pdFALSE;
  vTaskNotifyGiveFromISR(task, &higherPriorityTaskWoken);
  if (higherPriorityTaskWoken == pdTRUE) {
    portYIELD_FROM_ISR();
  }
}

}  // namespace bn::hw
