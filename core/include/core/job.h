#pragma once

#include "core/trace.h"

namespace bn::core {

// Work that is divided into short steps. Step() must return quickly, and
// returns whether there is more work. The executor can stop between any two
// steps.
class Job {
 public:
  // `part` is the part of the project that submits the job. Profiling builds
  // record it in the job's trace spans.
  constexpr Job() noexcept = default;
  explicit constexpr Job([[maybe_unused]] TracePart part) noexcept {
#if BN_TRACE_LEVEL >= 3
    part_ = part;
#endif
  }

#if BN_TRACE_LEVEL >= 3
  unsigned Source() const noexcept { return static_cast<unsigned>(part_); }
#endif
  virtual bool Step() noexcept = 0;

 protected:
  ~Job() = default;

#if BN_TRACE_LEVEL >= 3
 private:
  TracePart part_ = TracePart::kCore;
#endif
};

// Runs one job at a time for one task. docs/architecture.md (The job executor)
// explains how the firmware uses it.
//
// Only the submitting task calls these functions. After a successful Submit(),
// do not touch the job or its memory until Advance() returns false or Cancel()
// returns. Only then can you submit another job.
class JobExecutor {
 public:
  [[nodiscard]] virtual bool Submit(Job& job) noexcept = 0;
  // Lets the job advance, without waiting for it. Returns whether the job is
  // still outstanding.
  [[nodiscard]] virtual bool Advance() noexcept = 0;
  // Returns whether the end of a job wakes the application loop. If it does
  // not, the loop must schedule its next turn itself.
  virtual bool WakesLoop() const noexcept { return false; }
  // Discards the remaining steps, and waits for a step that is running.
  virtual void Cancel() noexcept = 0;

 protected:
  ~JobExecutor() = default;
};

}  // namespace bn::core
