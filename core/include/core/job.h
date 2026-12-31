#pragma once

#include "core/trace.h"

namespace bn::core {

// A bounded piece of work. Each step must return promptly, and returns true
// if there is more. The executor can stop between any two steps.
class Job {
 public:
  // Label a batch by the part submitting it, only in profiling builds.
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

// One producer, one outstanding job. The caller owns scheduling policy.
// After a successful Submit, leave the job and the memory it uses alone
// until Advance returns false or Cancel returns. Only the submitting task
// calls these functions. Collect the result before submitting another job.
class JobExecutor {
 public:
  [[nodiscard]] virtual bool Submit(Job& job) noexcept = 0;
  // Make progress without waiting. True while the job is outstanding.
  [[nodiscard]] virtual bool Advance() noexcept = 0;
  // True only if completion wakes the application loop from its normal
  // wait. Otherwise the loop must schedule another turn on its own.
  virtual bool WakesLoop() const noexcept { return false; }
  // Discard pending steps and wait for any step already under way.
  virtual void Cancel() noexcept = 0;

 protected:
  ~JobExecutor() = default;
};

}  // namespace bn::core
