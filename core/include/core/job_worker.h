#pragma once

#include <atomic>

#include "core/handoff.h"
#include "core/job.h"

namespace bn::core {

// A persistent worker with one slot. Only Work runs on the worker. The
// port supplies wakeups in both directions, each retained until consumed.
// The slot stays reserved until the producer collects it, even if the
// worker finishes before Submit returns. Handoff transfers the job's data.
// The cancellation flag is only a request to stop, never a data transfer.
class JobWorker : public JobExecutor {
 public:
  bool Submit(Job& job) noexcept final {
    if (pending_) {
      return false;
    }
    cancel_.store(false, std::memory_order_relaxed);
    pending_ = slot_.Give(&job);
    if (pending_) {
      Wake();
    }
    return pending_;
  }

  bool Advance() noexcept final {
    if (pending_ && slot_.Busy()) {
      return true;
    }
    pending_ = false;
    return false;
  }

  void Cancel() noexcept final {
    if (pending_) {
      cancel_.store(true, std::memory_order_relaxed);
      while (Advance()) {
        Wait();
      }
    }
  }

 protected:
  // Call once per wakeup. Signal the producer after this returns.
  void Work() noexcept {
    if (const auto job = slot_.Take()) {
      while (!cancel_.load(std::memory_order_relaxed) && (*job)->Step()) {
      }
      slot_.Done(true);
    }
  }

  ~JobWorker() = default;

 private:
  virtual void Wake() noexcept = 0;
  // A notification for a previous job may still be pending.
  virtual void Wait() noexcept = 0;

  Handoff<Job*, bool> slot_;
  std::atomic<bool> cancel_{false};
  bool pending_ = false;
};

}  // namespace bn::core
