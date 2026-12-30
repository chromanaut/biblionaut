#pragma once

#include <atomic>
#include <semaphore>
#include <thread>

#include "core/job_worker.h"

namespace bn::hw {

// The simulator's optional worker. The desktop loop keeps its usual turn
// interval. Only cancellation waits here for the worker to finish a step.
class DesktopJobWorker final : public core::JobWorker {
 public:
  DesktopJobWorker();
  DesktopJobWorker(const DesktopJobWorker&) = delete;
  DesktopJobWorker& operator=(const DesktopJobWorker&) = delete;
  ~DesktopJobWorker();

 private:
  void Wake() noexcept override;
  void Wait() noexcept override;
  void Run() noexcept;

  std::binary_semaphore ready_{0};
  std::atomic<bool> done_{false};
  std::atomic<bool> stop_{false};
  std::thread thread_;
};

}  // namespace bn::hw
