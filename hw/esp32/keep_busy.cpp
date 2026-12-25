#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <sdkconfig.h>

#include <array>
#include <cstddef>
#include <cstdint>

#include "hw/platform.h"

namespace bn::hw {

namespace {

// Each core has a task that does nothing useful as fast as it can. It has the
// priority of the application's loop, so on the loop's core FreeRTOS gives
// each of them a tick in turn, and everything of a higher priority, such as
// the timer that reads the buttons, runs as it always does.
constexpr UBaseType_t kPriority = tskIDLE_PRIORITY + 1;
constexpr std::uint32_t kStackBytes = 3072;
// How long the task works before it waits for a tick. The core's idle task
// runs in that tick. The watchdog monitors the idle task
// (app/firmware/sdkconfig.defaults).
constexpr TickType_t kWorkTicks = pdMS_TO_TICKS(250);
// How many times the task goes over its words between two looks at the clock,
// which takes well under a millisecond.
constexpr int kPasses = 64;

// The words that the task reads and writes, on its stack, which is internal
// RAM.
using Words = std::array<std::uint32_t, 128>;

// Reads and writes every word once.
void Work(Words& words) noexcept {
#if CONFIG_IDF_TARGET_ESP32S3
  // 16 bytes at a time. Of the uses of the processor whose current Espressif
  // publishes, 128-bit accesses on both cores draw the most: 108 mA with the
  // peripherals' clocks on, against 81 mA for 32-bit ones and 48 mA for a
  // processor that waits (ESP32-S3 datasheet, "Current Consumption in
  // Modem-sleep Mode"). The compiler does not use q0 itself.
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
  // Volatile, or the compiler would leave out work whose results nothing
  // reads.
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

// The tasks share nothing with their caller, and hold nothing that another
// task waits for, so the caller can suspend them wherever they are.
bool KeepProcessorBusy(bool busy) noexcept {
  static std::array<TaskHandle_t, portNUM_PROCESSORS> tasks{};
  bool work = busy;
  for (std::size_t core = 0; busy && core < tasks.size(); ++core) {
    if (tasks[core] == nullptr && xTaskCreatePinnedToCore(&WorkTask, "busy", kStackBytes, nullptr, kPriority,
                                                          &tasks[core], static_cast<BaseType_t>(core)) != pdPASS) {
      tasks[core] = nullptr;
      work = false;  // One core at work is not the load that the caller requested.
    }
  }
  for (TaskHandle_t task : tasks) {
    if (task != nullptr && work) {
      vTaskResume(task);  // Which changes nothing for a task that is not suspended.
    } else if (task != nullptr) {
      vTaskSuspend(task);
    }
  }
  return work == busy;
}

}  // namespace bn::hw
