#pragma once

#include "core/job.h"

namespace bn::test {

// A job executor that the test controls. Advance() runs one step of the job, as
// the cooperative executor does, except while the test sets `held`. The test
// also sets whether the executor wakes the loop.
class ControlledJobs final : public core::JobExecutor {
 public:
  bool Submit(core::Job& job) noexcept override {
    if (pending) {
      return false;
    }
    pending = &job;
    ++submitted;
    return true;
  }
  bool Advance() noexcept override {
    ++polls;
    if (pending && !held && !pending->Step()) {
      pending = nullptr;
    }
    return pending != nullptr;
  }
  bool WakesLoop() const noexcept override { return wakes; }
  void Cancel() noexcept override {
    if (pending) {
      ++canceled;
      pending = nullptr;
    }
  }

  core::Job* pending = nullptr;
  unsigned submitted = 0;
  unsigned canceled = 0;
  unsigned polls = 0;
  bool held = false;
  bool wakes = false;
};

}  // namespace bn::test
