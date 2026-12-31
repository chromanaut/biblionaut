#pragma once

#include <cstdint>

#include "core/job.h"
#include "core/trace.h"  // IWYU pragma: keep (default BN_TRACE_LEVEL)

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
  void Start() noexcept;

  bool Active() const noexcept { return state_ != State::kIdle; }
  bool Submitted() const noexcept { return state_ == State::kSubmitted || Waiting(); }
  bool Waiting() const noexcept { return state_ == State::kWaiting; }
  bool WillWake() const noexcept { return Submitted() && executor_.WakesLoop(); }

  // True while outstanding. A producer with room to fill another buffer
  // can poll with needsResult=false. Once it needs the result, the wait
  // lasts until collection or cancellation, however many times it polls.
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
