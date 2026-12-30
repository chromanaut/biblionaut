#pragma once

#include <atomic>
#include <optional>

// Hands work from one task to another and back, as safely on two cores as
// on one.
//
// The giver writes the data that the work will use, and hands the work over
// by passing a request to Give(). It then wakes the worker by its own means
// (a FreeRTOS notification on a device). The worker takes the request with
// Take(), does the work, and hands the work back by passing the result to
// Done(). Once Busy() reports that the work is back, the giver reads the
// result and anything else the worker wrote, and may write again.
//
// Each side sees what the other wrote before handing over, once it has
// received what was handed: Give() and Done() release those writes, and
// Take() and Busy() acquire them (std::memory_order). So all the data that
// the work shares belongs to the side that holds the work: to the giver
// while Busy() is false, and to the worker from a Take() that returns a
// request until Done(). Neither side touches the data while the other holds
// it. That is the whole rule, and this class cannot enforce it: only reading
// the code of each side shows that the rule is kept.
//
// It serves one giver and one worker, each in a separate task; the T5's
// refresh is one such pair (hw/s3panel/panel_controller.h). Its tests hand work back
// and forth between two threads, under a build with ThreadSanitizer
// (docs/checks.md).

namespace bn::core {

template <typename Request, typename Result>
class Handoff {
 public:
  // For the giver: hands `request` over. Returns false, and hands nothing
  // over, while the worker holds the work.
  [[nodiscard]] bool Give(const Request& request) noexcept {
    if (Busy()) {
      return false;
    }
    request_ = request;
    // Store this last: the worker may read everything written before it.
    busy_.store(true, std::memory_order_release);
    return true;
  }

  // For the giver: whether the worker holds the work, which has been handed
  // over and is not yet done.
  [[nodiscard]] bool Busy() const noexcept { return busy_.load(std::memory_order_acquire); }

  // For the giver, once Busy() is false: the result of the last work done,
  // or a default-constructed Result before any work is done.
  const Result& LastResult() const noexcept { return result_; }

  // For the worker: returns the request if work has been handed over and is
  // not yet done. The worker then holds the work until Done().
  [[nodiscard]] std::optional<Request> Take() const noexcept {
    if (!busy_.load(std::memory_order_acquire)) {
      return std::nullopt;
    }
    return request_;
  }

  // For the worker: marks the work done with `result`, and hands the work
  // back to the giver.
  void Done(const Result& result) noexcept {
    result_ = result;
    // Store this last: the giver may read everything written before it.
    busy_.store(false, std::memory_order_release);
  }

 private:
  Request request_{};
  Result result_{};
  std::atomic<bool> busy_{false};
};

}  // namespace bn::core
