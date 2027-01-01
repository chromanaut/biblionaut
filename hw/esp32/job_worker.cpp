#include "hw/platform.h"

#if defined(BN_DITHER_WORKER) || defined(BN_XML_WORKER)

#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>

#include "core/job_worker.h"
#include "core/metrics.h"
#include "esp32/loop.h"
#include "hw/trace_ids.h"

namespace bn::hw {

namespace {

static_assert(configNUMBER_OF_CORES == 2);

core::Counter startFailures{"job_start_failures"};

#ifdef BN_XML_WORKER
// Expat's callbacks and the inflater run on this stack.
constexpr unsigned kWorkerStack = 12288;
#else
constexpr unsigned kWorkerStack = 4096;
#endif

// The worker's task, on core 1. Its priority is below those of the touch task
// and the panel's refresh task. It blocks while it has no work.
class DeviceWorker final : public core::JobWorker {
 public:
  bool WakesLoop() const noexcept override { return true; }
  unsigned StackFree() const noexcept { return task_ != nullptr ? uxTaskGetStackHighWaterMark(task_) : 0; }
  bool Start() noexcept {
    return task_ != nullptr ||
           xTaskCreatePinnedToCore(Run, "bn_jobs", kWorkerStack, this, tskIDLE_PRIORITY + 1, &task_, 1) == pdPASS;
  }

 private:
  void Wake() noexcept override { xTaskNotifyGive(task_); }
  void Wait() noexcept override { (void)xSemaphoreTake(done_, portMAX_DELAY); }

  static void Run(void* arg) noexcept {
    auto& worker = *static_cast<DeviceWorker*>(arg);
    for (;;) {
      (void)ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
      worker.Work(kSpanJobQueue, kSpanJobRun);
      xSemaphoreGive(worker.done_);
      WakeLoop();
    }
  }

  TaskHandle_t task_ = nullptr;
  StaticSemaphore_t storage_ = {};
  SemaphoreHandle_t done_ = xSemaphoreCreateBinaryStatic(&storage_);
};

DeviceWorker& Worker() noexcept {
  static DeviceWorker worker;
  return worker;
}

}  // namespace

unsigned JobStackFree() noexcept { return Worker().StackFree(); }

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
  auto& worker = Worker();
  if (!worker.Start()) {
    startFailures.Add();
    return nullptr;
  }
  return &worker;
}

}  // namespace bn::hw

#else

namespace bn::hw {
core::JobExecutor* SystemJobs(JobUse) noexcept { return nullptr; }
unsigned JobStackFree() noexcept { return 0; }
}  // namespace bn::hw

#endif
