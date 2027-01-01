#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <semaphore>
#include <thread>

#include "core/job_worker.h"

namespace bn::hw {

// Runs jobs on a second thread of the desktop application. Only the worker that
// ForLoop() returns wakes the application's loop, so tests and other clients
// can construct their own workers without disturbing it.
class DesktopJobWorker final : public core::JobWorker {
 public:
  DesktopJobWorker();
  DesktopJobWorker(const DesktopJobWorker&) = delete;
  DesktopJobWorker& operator=(const DesktopJobWorker&) = delete;
  ~DesktopJobWorker();

  bool WakesLoop() const noexcept override;
  // Waits for at most `timeout` until the worker signals that it has finished a
  // job, and returns whether it did. Call it only on the thread that submits
  // the jobs. The signal may be a previous job's, so use Advance() to find out
  // whether the result is ready.
  bool WaitForCompletion(std::chrono::milliseconds timeout) noexcept;
  static DesktopJobWorker* ForLoop() noexcept;

 private:
  void Wake() noexcept override;
  void Wait() noexcept override;
  void Run() noexcept;

  std::binary_semaphore ready_{0};
  std::mutex mutex_;
  std::condition_variable completion_;
  bool done_ = false;
  std::atomic<bool> stop_{false};
  std::thread thread_;
};

}  // namespace bn::hw
