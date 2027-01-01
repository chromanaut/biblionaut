#pragma once

#include <atomic>

#include "core/handoff.h"
#include "core/job.h"
#include "core/trace.h"
#if BN_TRACE_LEVEL >= 3
#include <cstdint>
#endif

namespace bn::core {

// Runs jobs on another task, one at a time. Each port derives its executor from
// this class, calls Work() on the worker's task, and implements the wakeups. A
// wakeup must persist until the other side consumes it.
//
// A job stays outstanding until the submitting task collects it with Advance(),
// even if the worker finishes earlier. A Handoff passes the job's data between
// the tasks. The cancellation flag passes no data, and only tells the worker to
// stop.
class JobWorker : public JobExecutor {
 public:
  bool Submit(Job& job) noexcept final {
    if (pending_) {
      return false;
    }
    cancel_.store(false, std::memory_order_relaxed);
#if BN_TRACE_LEVEL >= 3
    // Give() publishes this time with the job. Submit() writes it again only
    // after Advance() has collected the job.
    queuedAt_ = TraceNow();
#endif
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
  // For the worker's task: runs the job, if there is one. Call this once for
  // each wakeup, and wake the submitting task after it returns. `queue` and
  // `run` are the port's trace IDs for the time in the queue and on the worker.
  void Work([[maybe_unused]] SpanId queue, [[maybe_unused]] SpanId run) noexcept {
    if (const auto job = slot_.Take()) {
#if BN_TRACE_LEVEL >= 3
      TraceSpanSince(queue, queuedAt_, (*job)->Source());
      const std::uint32_t start = TraceNow();
      std::uint32_t steps = 0;
#endif
      while (!cancel_.load(std::memory_order_relaxed)) {
#if BN_TRACE_LEVEL >= 3
        ++steps;
#endif
        if (!(*job)->Step()) {
          break;
        }
      }
#if BN_TRACE_LEVEL >= 3
      TraceSpanSince(run, start, steps);
#endif
      slot_.Done(true);
    }
  }

  ~JobWorker() = default;

 private:
  virtual void Wake() noexcept = 0;
  // Waits for a wakeup from the worker. The wakeup may be left over from an
  // earlier job.
  virtual void Wait() noexcept = 0;

#if BN_TRACE_LEVEL >= 3
  std::uint32_t queuedAt_ = 0;
#endif
  Handoff<Job*, bool> slot_;
  std::atomic<bool> cancel_{false};
  bool pending_ = false;
};

}  // namespace bn::core
