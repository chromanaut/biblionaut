#include "esp32/loop.h"

#include <esp_attr.h>
#include <esp_err.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <sdkconfig.h>

#include <atomic>
#include <cstdint>

#include "hw/platform.h"

namespace bn::hw {

namespace {

// How long the loop waits for its next turn when the application has work
// pending.
constexpr TickType_t kBusyTicks = pdMS_TO_TICKS(10);

// How long the loop waits when the application has no work. A chip that can
// sleep does so only if nothing is due for longer than
// CONFIG_FREERTOS_IDLE_TIME_BEFORE_SLEEP ticks, which sdkconfig.power sets
// to the minimum, two. Three ticks is the shortest wait that is always
// longer. A firmware that cannot sleep gains nothing by waiting longer, and
// waits as long as when it is busy.
#if CONFIG_PM_ENABLE
constexpr TickType_t kIdleTicks = pdMS_TO_TICKS(30);
#else
constexpr TickType_t kIdleTicks = kBusyTicks;
#endif

// The task that waits in WaitForTurn(): null until it first waits there.
std::atomic<TaskHandle_t> loopTask{nullptr};

// The light sleep mark, in RTC memory, which keeps its contents through a
// restart and loses them when the power goes: after power comes on it holds
// noise, which matches neither word. It also survives the reset of the RTC
// watchdog, which resets the chip's RTC part as well: an X4 that the RTC
// watchdog reset inside a light sleep reported the mark at its next start.
// The sleep callbacks write it, in the idle task, and the first call of
// SleepMarkAtStart() reads it at start, before the chip can first sleep, so
// no two tasks reach it at once.
// It is not an atomic, which would be initialized at start and so erase
// what the previous run left.
RTC_NOINIT_ATTR std::uint32_t lightSleepMark;
constexpr std::uint32_t kMarkAsleep = 0x534C4550;  // "SLEP"
constexpr std::uint32_t kMarkAwake = 0x57414B45;   // "WAKE"

// Reads the mark, then clears it, so that a run in which no light sleep
// sets it leaves no mark for the next.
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
  // Both fail in a firmware built without power management, and the hold
  // then does nothing.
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
// pull. This changes the pull of that state alone.
void KeepPullUpThroughSleep(gpio_num_t pin) noexcept { (void)gpio_sleep_set_pull_mode(pin, GPIO_PULLUP_ONLY); }
void KeepPullDownThroughSleep(gpio_num_t pin) noexcept { (void)gpio_sleep_set_pull_mode(pin, GPIO_PULLDOWN_ONLY); }

void WaitForTurn(bool idle) noexcept {
  static AwakeHold working("loop");
  if (loopTask.load(std::memory_order_relaxed) == nullptr) {
    loopTask.store(xTaskGetCurrentTaskHandle(), std::memory_order_relaxed);
  }
  // With work pending, the chip stays awake and at full speed between turns
  // as well as during them. With no work, it follows its power mode.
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
