#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <semaphore>
#include <thread>

#include "core/job_worker.h"

namespace bn::hw {

// Only the shared simulator worker wakes the application loop. Tests and
// other clients can make their own worker without interrupting that loop.
class DesktopJobWorker final : public core::JobWorker {
 public:
  DesktopJobWorker();
  DesktopJobWorker(const DesktopJobWorker&) = delete;
  DesktopJobWorker& operator=(const DesktopJobWorker&) = delete;
  ~DesktopJobWorker();

  bool WakesLoop() const noexcept override;
  // Wait only on the producer thread. A signal can be left from a
  // previous job. Advance() still decides if the result is ready.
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
