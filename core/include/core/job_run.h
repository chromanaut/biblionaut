#pragma once

#include <cstdint>

#include "core/job.h"

namespace bn::core {

// One client's use of the shared slot. If another client already holds it,
// Advance runs one step locally per call. Neither Advance nor Cancel can
// collect or discard the other client's work.
//
// Keep the job, its buffers and the executor alive until this object is
// destroyed, or cancel explicitly before releasing them. Only the producer
// calls these functions. Do not touch the job between Start and completion.
class JobRun {
 public:
  JobRun(JobExecutor& executor, Job& job) noexcept : executor_(executor), job_(job) {}
  JobRun(const JobRun&) = delete;
  JobRun& operator=(const JobRun&) = delete;
  ~JobRun() { Cancel(); }

  // Starting an outstanding job again leaves it alone.
  void Start() noexcept {
    if (!Active()) {
      state_ = executor_.Submit(job_) ? State::kSubmitted : State::kLocal;
    }
  }

  bool Active() const noexcept { return state_ != State::kIdle; }
  bool Submitted() const noexcept { return state_ == State::kSubmitted; }

  bool WillWake() const noexcept { return Submitted() && executor_.WakesLoop(); }

  // True if there is still work outstanding. Never waits for a worker.
  [[nodiscard]] bool Advance() noexcept {
    if (Active() && (Submitted() ? executor_.Advance() : job_.Step())) {
      return true;
    }
    state_ = State::kIdle;
    return false;
  }

  void Cancel() noexcept {
    if (Submitted()) {
      executor_.Cancel();
    }
    state_ = State::kIdle;
  }

 private:
  enum class State : std::uint8_t { kIdle, kSubmitted, kLocal };
  JobExecutor& executor_;
  Job& job_;
  State state_ = State::kIdle;
};

}  // namespace bn::core
