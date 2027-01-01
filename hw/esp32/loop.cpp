#include "esp32/loop.h"

#include <esp_attr.h>
#include <esp_err.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <atomic>
#include <cstdint>

#include "hw/platform.h"

namespace bn::hw {

namespace {

// The loop's wait while the application has work pending.
constexpr TickType_t kBusyTicks = pdMS_TO_TICKS(10);

// The loop's wait while the application has no work. The chip sleeps only if
// nothing is due for longer than CONFIG_FREERTOS_IDLE_TIME_BEFORE_SLEEP ticks,
// which sdkconfig.power sets to the minimum, two. Three ticks is the shortest
// wait that is always longer.
constexpr TickType_t kIdleTicks = pdMS_TO_TICKS(30);

// The task that waits in WaitForTurn(): null until it first waits there.
std::atomic<TaskHandle_t> loopTask{nullptr};

// The light sleep mark. RTC memory keeps its contents through a restart, even
// one by the RTC watchdog, which also resets the chip's RTC part (seen on an
// X4). After the power comes on, it holds noise, which matches neither word.
//
// The mark is not an atomic, because the initialization of an atomic at start
// would erase it. It needs no lock: SleepMarkAtStart() first reads it before
// the chip can sleep, and after that only the sleep callbacks in the idle task
// write it.
RTC_NOINIT_ATTR std::uint32_t lightSleepMark;
constexpr std::uint32_t kMarkAsleep = 0x534C4550;  // "SLEP"
constexpr std::uint32_t kMarkAwake = 0x57414B45;   // "WAKE"

// Clears the mark after reading it, so that a run that never sleeps leaves no
// mark for the next run.
SleepMark ReadSleepMark() noexcept {
  const std::uint32_t mark = lightSleepMark;
  lightSleepMark = 0;
  if (mark == kMarkAsleep) {
    return SleepMark::kAsleep;
  }
  if (mark == kMarkAwake) {
    return SleepMark::kAwake;
  }
  return SleepMark::kNotKnown;
}

}  // namespace

void MarkLightSleep(bool asleep) noexcept { lightSleepMark = asleep ? kMarkAsleep : kMarkAwake; }

SleepMark SleepMarkAtStart() noexcept {
  static const SleepMark kAtStart = ReadSleepMark();
  return kAtStart;
}

AwakeHold::AwakeHold(const char* name) noexcept {
  // If ESP-IDF has no memory for a lock, the hold works without that lock.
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

// At start, ESP-IDF gives every pin a state for light sleep: off, and without a
// pull. These functions change only the pull of that state.
void KeepPullUpThroughSleep(gpio_num_t pin) noexcept { (void)gpio_sleep_set_pull_mode(pin, GPIO_PULLUP_ONLY); }
void KeepPullDownThroughSleep(gpio_num_t pin) noexcept { (void)gpio_sleep_set_pull_mode(pin, GPIO_PULLDOWN_ONLY); }

void WaitForTurn(bool idle) noexcept {
  static AwakeHold working("loop");
  if (loopTask.load(std::memory_order_relaxed) == nullptr) {
    loopTask.store(xTaskGetCurrentTaskHandle(), std::memory_order_relaxed);
  }
  // While work is pending, the chip stays awake and at full speed between turns
  // too.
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
