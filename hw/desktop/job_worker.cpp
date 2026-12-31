#include "desktop/job_worker.h"

#include <cstdlib>
#include <string_view>

#include "hw/platform.h"
#include "hw/trace_ids.h"

namespace bn::hw {

DesktopJobWorker::DesktopJobWorker() : thread_([this] { Run(); }) {}

DesktopJobWorker::~DesktopJobWorker() {
  Cancel();
  stop_.store(true);
  Wake();
  thread_.join();
}

void DesktopJobWorker::Wake() noexcept { ready_.release(); }

void DesktopJobWorker::Wait() noexcept {
  // Like the device's binary semaphore, retain at most one completion.
  // Cancel checks the slot again if the signal came from a previous job.
  while (!done_.exchange(false)) {
    done_.wait(false);
  }
}

void DesktopJobWorker::Run() noexcept {
  for (;;) {
    ready_.acquire();
    if (stop_.load()) {
      return;
    }
    Work(kSpanJobQueue, kSpanJobRun);
    done_.store(true);
    done_.notify_one();
  }
}

unsigned JobStackFree() noexcept { return 0; }

core::JobExecutor* SystemJobs(JobUse use) noexcept {
  // NOLINTNEXTLINE(concurrency-mt-unsafe): the simulator leaves the environment alone.
  const char* enabled = std::getenv(use == JobUse::kPictures ? "BN_PICTURE_JOBS" : "BN_IMPORT_JOBS");
  if (!enabled || std::string_view(enabled) != "1") {
    return nullptr;
  }
  static DesktopJobWorker worker;
  return &worker;
}

}  // namespace bn::hw
