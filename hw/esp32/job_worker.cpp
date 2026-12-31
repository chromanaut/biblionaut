#include "hw/platform.h"

#if defined(BN_DITHER_WORKER) || defined(BN_XML_WORKER)

#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>

#include <atomic>
#include <cstdint>

#include "core/job_worker.h"
#include "core/trace.h"
#include "esp32/loop.h"
#include "hw/trace_ids.h"

namespace bn::hw {

namespace {

static_assert(configNUMBER_OF_CORES == 2);

#ifdef BN_XML_WORKER
// Expat callbacks and the inflater run on this stack.
constexpr unsigned kWorkerStack = 12288;
#else
constexpr unsigned kWorkerStack = 4096;
#endif

// Below touch and panel refresh. Block on every handoff when idle.
class DeviceWorker final : public core::JobWorker {
 public:
  bool WakesLoop() const noexcept override { return true; }
  bool Start() noexcept {
    return task_ != nullptr ||
           xTaskCreatePinnedToCore(Run, "bn_jobs", kWorkerStack, this, tskIDLE_PRIORITY + 1, &task_, 1) == pdPASS;
  }

 private:
  void Wake() noexcept override {
#if BN_TRACE_LEVEL >= 3
    queued_.store(BN_TRACE_NOW(), std::memory_order_relaxed);
#endif
    xTaskNotifyGive(task_);
  }
  void Wait() noexcept override { (void)xSemaphoreTake(done_, portMAX_DELAY); }

  static void Run(void* arg) noexcept {
    auto& worker = *static_cast<DeviceWorker*>(arg);
    for (;;) {
      (void)ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
#if BN_TRACE_LEVEL >= 3
      BN_TRACE_SPAN_SINCE(kSpanJobQueue, worker.queued_.load(std::memory_order_relaxed), 0);
#endif
      {
        BN_TRACE_PROFILE_SCOPE(kSpanJobRun);
        worker.Work();
      }
      xSemaphoreGive(worker.done_);
      WakeLoop();
    }
  }

  TaskHandle_t task_ = nullptr;
  StaticSemaphore_t storage_ = {};
  SemaphoreHandle_t done_ = xSemaphoreCreateBinaryStatic(&storage_);
#if BN_TRACE_LEVEL >= 3
  std::atomic<std::uint32_t> queued_{0};
#endif
};

}  // namespace

core::JobExecutor* SystemJobs([[maybe_unused]] JobUse use) noexcept {
#ifndef BN_DITHER_WORKER
  if (use == JobUse::kPictures) {
    return nullptr;
  }
#endif
#ifndef BN_XML_WORKER
  if (use == JobUse::kImports) {
    return nullptr;
  }
#endif
  static DeviceWorker worker;
  return worker.Start() ? &worker : nullptr;
}

}  // namespace bn::hw

#else

namespace bn::hw {
core::JobExecutor* SystemJobs(JobUse) noexcept { return nullptr; }
}  // namespace bn::hw

#endif
