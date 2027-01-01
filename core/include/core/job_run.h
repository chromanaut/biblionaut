#pragma once

#include <cstdint>

#include "core/job.h"
#include "core/trace.h"  // IWYU pragma: keep (default BN_TRACE_LEVEL)

namespace bn::core {

// Runs one job of one client, through an executor that other clients share. If
// the executor is busy with another client's job at Start(), each call to
// Advance() runs one step of this job on the caller's task instead. JobRun
// never collects or cancels another client's job.
//
// The job, its buffers, and the executor must outlast this object, unless the
// client calls Cancel() before it frees them. Only the submitting task calls
// these functions. Do not touch the job from Start() until Advance() returns
// false or Cancel() returns. docs/architecture.md (The job executor) gives an
// example.
class JobRun {
 public:
  JobRun(JobExecutor& executor, Job& job) noexcept : executor_(executor), job_(job) {}
  JobRun(const JobRun&) = delete;
  JobRun& operator=(const JobRun&) = delete;
  ~JobRun() { Cancel(); }

  // Starts the job. Does nothing if the job is already outstanding.
  void Start() noexcept;

  bool Active() const noexcept { return state_ != State::kIdle; }
  bool Submitted() const noexcept { return state_ == State::kSubmitted || Waiting(); }
  bool Waiting() const noexcept { return state_ == State::kWaiting; }
  bool WillWake() const noexcept { return Submitted() && executor_.WakesLoop(); }

  // Returns whether the job is still outstanding. Pass false for `needsResult`
  // if the client can still do other work, such as filling another buffer.
  // If a submitted job is still outstanding after a call with true, Waiting()
  // stays true until the job ends or the client calls Cancel().
  [[nodiscard]] bool Advance(bool needsResult = true) noexcept;
  void Cancel() noexcept;

 private:
  enum class State : std::uint8_t { kIdle, kSubmitted, kWaiting, kLocal };
  void Finish() noexcept;

#if BN_TRACE_LEVEL >= 3
  std::uint32_t waitingSince_ = 0;
#endif
  JobExecutor& executor_;
  Job& job_;
  State state_ = State::kIdle;
};

}  // namespace bn::core
