#include "core/job_run.h"

#include "core/metrics.h"
#include "core/trace.h"
#include "core/trace_ids.h"

namespace bn::core {
namespace {

// One count per job, independent of how often the producer polls it.
Counter submitted{"jobs_submitted"};
Counter local{"jobs_local"};
Counter waited{"jobs_waited"};
Counter completed{"jobs_completed"};
Counter canceled{"jobs_canceled"};

}  // namespace

void JobRun::Start() noexcept {
  if (Active()) {
    return;
  }
  if (executor_.Submit(job_)) {
    state_ = State::kSubmitted;
    submitted.Add();
  } else {
    state_ = State::kLocal;
    local.Add();
  }
}

bool JobRun::Advance(bool needsResult) noexcept {
  if (!Active()) {
    return false;
  }
  if (Submitted() ? executor_.Advance() : job_.Step()) {
    if (needsResult && state_ == State::kSubmitted) {
      state_ = State::kWaiting;
      waited.Add();
#if BN_TRACE_LEVEL >= 3
      waitingSince_ = TraceNow();
#endif
    }
    return true;
  }
  completed.Add();
  Finish();
  return false;
}

void JobRun::Cancel() noexcept {
  if (!Active()) {
    return;
  }
  if (Submitted()) {
    BN_TRACE_PROFILE_SCOPE(kSpanJobCancel);
    executor_.Cancel();
  }
  canceled.Add();
  Finish();
}

void JobRun::Finish() noexcept {
#if BN_TRACE_LEVEL >= 3
  if (Waiting()) {
    TraceSpanSince(kSpanJobWait, waitingSince_);
  }
#endif
  state_ = State::kIdle;
}

}  // namespace bn::core
