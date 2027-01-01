#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <sdkconfig.h>

#include <array>
#include <cstddef>
#include <cstdint>

#include "hw/platform.h"

namespace bn::hw {

namespace {

// Each core has a task that keeps it busy with useless work. The task has the
// priority of the application's loop, so on the loop's core FreeRTOS switches
// between the two at every tick. Tasks of a higher priority, such as the timer
// that reads the buttons, run as usual.
constexpr UBaseType_t kPriority = tskIDLE_PRIORITY + 1;
constexpr std::uint32_t kStackBytes = 3072;
// The time that the task works before it waits for a tick. The core's idle
// task, which the watchdog monitors (app/firmware/sdkconfig.defaults), runs in
// that tick.
constexpr TickType_t kWorkTicks = pdMS_TO_TICKS(250);
// The number of passes over the words between two readings of the clock. They
// need well under a millisecond.
constexpr int kPasses = 64;

// The words that the task reads and writes. They are on its stack, in internal
// RAM.
using Words = std::array<std::uint32_t, 128>;

// Reads and writes every word once.
void Work(Words& words) noexcept {
#if CONFIG_IDF_TARGET_ESP32S3
  // Of the loads whose current Espressif publishes, 128-bit accesses on both
  // cores draw the most: 108 mA with the peripherals' clocks on, compared with
  // 81 mA for 32-bit accesses and 48 mA for a processor that waits (ESP32-S3
  // datasheet, "Current Consumption in Modem-sleep Mode"). The compiler does
  // not use q0 itself.
  std::uint32_t* from = words.data();
  std::uint32_t* to = words.data();
  for (std::size_t i = 0; i < words.size(); i += 16) {
    // NOLINTNEXTLINE(portability-no-assembler): the compiler has no other way to these instructions.
    asm volatile(
        "ee.vld.128.ip q0, %0, 16\n"
        "ee.vst.128.ip q0, %1, 16\n"
        "ee.vld.128.ip q0, %0, 16\n"
        "ee.vst.128.ip q0, %1, 16\n"
        "ee.vld.128.ip q0, %0, 16\n"
        "ee.vst.128.ip q0, %1, 16\n"
        "ee.vld.128.ip q0, %0, 16\n"
        "ee.vst.128.ip q0, %1, 16\n"
        : "+r"(from), "+r"(to)
        :
        : "memory");
  }
#else
  // Without volatile, the compiler would remove this work, because nothing
  // reads its results.
  for (volatile std::uint32_t& word : words) {
    word = (word * 1664525U) + 1013904223U;
  }
#endif
}

void WorkTask(void* /*context*/) noexcept {
  alignas(16) Words words{};
  while (true) {
    const TickType_t began = xTaskGetTickCount();
    while (xTaskGetTickCount() - began < kWorkTicks) {
      for (int pass = 0; pass < kPasses; ++pass) {
        Work(words);
      }
    }
    vTaskDelay(1);
  }
}

}  // namespace

// The tasks share nothing with their caller, and hold nothing that another task
// waits for, so the caller can suspend them at any point.
bool KeepProcessorBusy(bool busy) noexcept {
  static std::array<TaskHandle_t, portNUM_PROCESSORS> tasks{};
  bool work = busy;
  for (std::size_t core = 0; busy && core < tasks.size(); ++core) {
    if (tasks[core] == nullptr && xTaskCreatePinnedToCore(&WorkTask, "busy", kStackBytes, nullptr, kPriority,
                                                          &tasks[core], static_cast<BaseType_t>(core)) != pdPASS) {
      tasks[core] = nullptr;
      work = false;  // Without every core, this is not the load that the caller requested.
    }
  }
  for (TaskHandle_t task : tasks) {
    if (task != nullptr && work) {
      vTaskResume(task);  // Does nothing if the task is not suspended.
    } else if (task != nullptr) {
      vTaskSuspend(task);
    }
  }
  return work == busy;
}

}  // namespace bn::hw
