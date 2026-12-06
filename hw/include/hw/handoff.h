#pragma once

#include <atomic>
#include <optional>

// Work handed from one task to another and back, as safe on two cores as
// on one.
//
// The giver writes whatever the work is to use, and hands it over with
// Give(), which takes a request; it then wakes the worker in a way of its
// own (a FreeRTOS notification on a device). The worker Take()s the request,
// does the work, and hands it back with Done(), which takes the result. Once
// Busy() says the work is back, the giver reads the result and whatever
// else the worker wrote, and may write again.
//
// What one side wrote before handing over is seen by the other once it has
// what was handed: Give() and Done() release it, and Take() and Busy()
// acquire it (std::memory_order). So everything the work shares is the
// side's that holds it: the giver's while Busy() is false, the worker's
// from a Take() that gave a request until Done(). Neither side touches it
// while the other holds it. That is the whole of the rule, and nothing here
// can hold a side to it: it is kept by reading the code of each side.
//
// One giver and one worker, each a task of its own: the T5's refresh is
// one (t5/panel_controller.h). Its tests hand work back and forth on two
// threads, which a build with ThreadSanitizer watches (docs/checks.md).

namespace bn::hw {

template <typename Request, typename Result>
class Handoff {
 public:
  // The giver: hands `request` over. False, handing nothing, while the
  // worker holds the work.
  [[nodiscard]] bool Give(const Request& request) noexcept {
    if (Busy()) {
      return false;
    }
    request_ = request;
    // Last: what was written before it is the worker's to read.
    busy_.store(true, std::memory_order_release);
    return true;
  }

  // The giver: whether the worker holds the work, given and not yet done.
  [[nodiscard]] bool Busy() const noexcept { return busy_.load(std::memory_order_acquire); }

  // The giver, once Busy() is false: the result of the work done last, or
  // a Result made by default before any.
  const Result& LastResult() const noexcept { return result_; }

  // The worker: the request, if work has been handed over and not yet
  // done; the work is then the worker's until Done().
  [[nodiscard]] std::optional<Request> Take() const noexcept {
    if (!busy_.load(std::memory_order_acquire)) {
      return std::nullopt;
    }
    return request_;
  }

  // The worker: the work is done, with `result`, and is the giver's again.
  void Done(const Result& result) noexcept {
    result_ = result;
    // Last: what was written before it is the giver's to read.
    busy_.store(false, std::memory_order_release);
  }

 private:
  Request request_{};
  Result result_{};
  std::atomic<bool> busy_{false};
};

}  // namespace bn::hw
