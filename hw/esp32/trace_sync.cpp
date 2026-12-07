#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

#include <cstddef>
#include <cstdint>

#include "hw/platform.h"
#include "hw/task_numbers.h"

namespace bn::hw {

namespace {

// How many tasks get their own number in a trace. Later ones share
// core::kTraceTaskOther.
constexpr std::size_t kMaxNumberedTasks = 12;
static_assert(kMaxNumberedTasks < core::kTraceTaskOther);

class EspTraceSync final : public core::TraceSync {
 public:
  // A critical section, in the form that is also valid inside an interrupt
  // handler, so interrupts can record trace instants.
  void Lock() noexcept override { portENTER_CRITICAL_SAFE(&lock_); }
  void Unlock() noexcept override { portEXIT_CRITICAL_SAFE(&lock_); }

  // Returns the calling task's number, which the task receives the first
  // time it records something (hw/task_numbers.h).
  std::uint8_t CurrentTask() noexcept override {
    if (xPortInIsrContext() != 0) {
      return core::kTraceTaskInterrupt;
    }
    return tasks_.NumberOf(xTaskGetCurrentTaskHandle(), *this).value_or(core::kTraceTaskOther);
  }

 private:
  portMUX_TYPE lock_ = portMUX_INITIALIZER_UNLOCKED;
  TaskNumbers<TaskHandle_t, kMaxNumberedTasks> tasks_;
};

}  // namespace

core::TraceSync& SystemTraceSync() noexcept {
  static EspTraceSync instance;
  return instance;
}

}  // namespace bn::hw
