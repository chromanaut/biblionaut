#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>

#include "hw/platform.h"

namespace bn::hw {

namespace {

// How many tasks get their own number in a trace. Later ones share
// core::kTraceTaskOther.
constexpr std::size_t kMaxNumberedTasks = 12;

class EspTraceSync final : public core::TraceSync {
 public:
  // A critical section, in the form that is also valid inside an interrupt
  // handler, so interrupts can record trace instants.
  void Lock() noexcept override { portENTER_CRITICAL_SAFE(&lock_); }
  void Unlock() noexcept override { portEXIT_CRITICAL_SAFE(&lock_); }

  // Tasks are numbered in the order they first record something.
  std::uint8_t CurrentTask() noexcept override {
    if (xPortInIsrContext() != 0) {
      return core::kTraceTaskInterrupt;
    }
    // The handle is a pointer in disguise, and it is the handle that is not
    // going to change here, not what it points to.
    // NOLINTNEXTLINE(misc-misplaced-const)
    const TaskHandle_t task = xTaskGetCurrentTaskHandle();

    // Entries are written once and the count only grows, so the table can be
    // searched without the lock; only adding to it needs one. An entry is
    // written before the count that takes it in, so whoever sees the count,
    // on either core, sees the entries below it.
    const std::size_t known = count_.load(std::memory_order_acquire);
    for (std::size_t i = 0; i < known; ++i) {
      if (tasks_[i] == task) {
        return static_cast<std::uint8_t>(i);
      }
    }

    std::uint8_t number = core::kTraceTaskOther;
    portENTER_CRITICAL(&lock_);
    const std::size_t count = count_.load(std::memory_order_relaxed);
    if (count < kMaxNumberedTasks) {
      tasks_[count] = task;
      number = static_cast<std::uint8_t>(count);
      count_.store(count + 1, std::memory_order_release);
    }
    portEXIT_CRITICAL(&lock_);
    return number;
  }

 private:
  portMUX_TYPE lock_ = portMUX_INITIALIZER_UNLOCKED;
  std::array<TaskHandle_t, kMaxNumberedTasks> tasks_{};
  std::atomic<std::size_t> count_{0};
};

}  // namespace

core::TraceSync& SystemTraceSync() noexcept {
  static EspTraceSync instance;
  return instance;
}

}  // namespace bn::hw
