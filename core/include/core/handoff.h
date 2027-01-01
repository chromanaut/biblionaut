#pragma once

#include <atomic>
#include <optional>

// Passes work from one task to another and back, safely on one or two cores.
//
// The *giver* writes the data for the work, passes a request to Give(), and
// then wakes the worker by its own means, such as a FreeRTOS notification. The
// *worker* calls Take(), does the work, and passes the result to Done(). Once
// Busy() returns false, the giver can read the result and everything else that
// the worker wrote.
//
// Only one side at a time may touch the data that the two sides share: the
// giver while Busy() is false, and the worker from a successful Take() until
// Done(). Give() and Done() release each side's writes, and Take() and Busy()
// acquire them (std::memory_order). This class cannot enforce the rule, so
// check the code of both sides.
//
// Used by one giver and one worker, each in its own task. docs/architecture.md
// explains where the firmware uses handoffs.

namespace bn::core {

template <typename Request, typename Result>
class Handoff {
 public:
  // For the giver: passes `request` to the worker. Returns false and does
  // nothing if the worker has not finished the previous request.
  [[nodiscard]] bool Give(const Request& request) noexcept {
    if (Busy()) {
      return false;
    }
    request_ = request;
    // Store this last. A worker that reads `true` then also sees everything
    // that the giver wrote before it.
    busy_.store(true, std::memory_order_release);
    return true;
  }

  // For the giver: returns whether a request is unfinished.
  [[nodiscard]] bool Busy() const noexcept { return busy_.load(std::memory_order_acquire); }

  // For the giver, once Busy() is false: returns the result of the last
  // request, or a default-constructed Result if there was no request.
  const Result& LastResult() const noexcept { return result_; }

  // For the worker: returns the request, or std::nullopt if there is none.
  [[nodiscard]] std::optional<Request> Take() const noexcept {
    if (!busy_.load(std::memory_order_acquire)) {
      return std::nullopt;
    }
    return request_;
  }

  // For the worker: finishes the request, and passes `result` to the giver.
  void Done(const Result& result) noexcept {
    result_ = result;
    // Store this last. A giver that reads `false` then also sees everything
    // that the worker wrote before it.
    busy_.store(false, std::memory_order_release);
  }

 private:
  Request request_{};
  Result result_{};
  std::atomic<bool> busy_{false};
};

}  // namespace bn::core
