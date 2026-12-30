#pragma once

#include "core/job.h"

namespace bn::core {

// One step per visit, on the caller's task.
class CooperativeJobs final : public JobExecutor {
 public:
  bool Submit(Job& job) noexcept override {
    if (job_ != nullptr) {
      return false;
    }
    job_ = &job;
    return true;
  }
  bool Advance() noexcept override {
    if (job_ != nullptr && job_->Step()) {
      return true;
    }
    job_ = nullptr;
    return false;
  }
  void Cancel() noexcept override { job_ = nullptr; }

 private:
  Job* job_ = nullptr;
};

}  // namespace bn::core
