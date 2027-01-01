#include "desktop/job_worker.h"

#include <chrono>
#include <cstdlib>
#include <mutex>
#include <string_view>

#include "hw/platform.h"
#include "hw/trace_ids.h"

namespace bn::hw {

namespace {
bool Enabled(JobUse use) noexcept {
  // NOLINTNEXTLINE(concurrency-mt-unsafe): the simulator leaves the environment alone.
  const char* enabled = std::getenv(use == JobUse::kPictures ? "BN_PICTURE_JOBS" : "BN_IMPORT_JOBS");
  return enabled != nullptr && std::string_view(enabled) == "1";
}
}  // namespace

DesktopJobWorker* DesktopJobWorker::ForLoop() noexcept {
  static const bool kEnabled = Enabled(JobUse::kPictures) || Enabled(JobUse::kImports);
  if (!kEnabled) {
    return nullptr;
  }
  static DesktopJobWorker worker;
  return &worker;
}

bool DesktopJobWorker::WakesLoop() const noexcept { return this == ForLoop(); }

DesktopJobWorker::DesktopJobWorker() : thread_([this] { Run(); }) {}

DesktopJobWorker::~DesktopJobWorker() {
  Cancel();
  stop_.store(true);
  Wake();
  thread_.join();
}

void DesktopJobWorker::Wake() noexcept { ready_.release(); }

void DesktopJobWorker::Wait() noexcept {
  // Keeps at most one completion, like the device's binary semaphore. The
  // signal may be a previous job's, so Cancel() checks for the result again
  // after each wait.
  std::unique_lock lock(mutex_);
  completion_.wait(lock, [this] { return done_; });
  done_ = false;
}

bool DesktopJobWorker::WaitForCompletion(std::chrono::milliseconds timeout) noexcept {
  std::unique_lock lock(mutex_);
  const bool signaled = completion_.wait_for(lock, timeout, [this] { return done_; });
  done_ = false;
  return signaled;
}

void DesktopJobWorker::Run() noexcept {
  for (;;) {
    ready_.acquire();
    if (stop_.load()) {
      return;
    }
    Work(kSpanJobQueue, kSpanJobRun);
    {
      const std::lock_guard lock(mutex_);
      done_ = true;
    }
    completion_.notify_one();
  }
}

unsigned JobStackFree() noexcept { return 0; }

core::JobExecutor* SystemJobs(JobUse use) noexcept { return Enabled(use) ? DesktopJobWorker::ForLoop() : nullptr; }

}  // namespace bn::hw
