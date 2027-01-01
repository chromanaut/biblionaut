#include "checks/timed_input.h"

#include <algorithm>

namespace bn::checks {

bool TimedInput::Idle() const noexcept { return !armed_.load() && taken_ == count_; }

bool TimedInput::Arm(std::uint64_t now, std::span<const Step> steps) noexcept {
  if (!Idle() || steps.empty() || steps.size() > kCapacity || !std::ranges::is_sorted(steps, {}, &Step::afterUs)) {
    return false;
  }
  std::ranges::copy(steps, steps_.begin());
  count_ = steps.size();
  start_ = now;
  taken_ = 0;
  ready_.store(0);
  // This store gives the whole script to the timer task. Until that task clears
  // armed_, the application must not change the script.
  armed_.store(true);
  return true;
}

bool TimedInput::Sample(std::uint64_t now) noexcept {
  if (!armed_.load()) {
    return false;
  }
  const std::size_t first = ready_.load();
  std::size_t at = first;
  while (at < count_ && now >= start_ + steps_[at].afterUs) {
    const Step& step = steps_[at];
    const auto late = static_cast<std::uint32_t>(now - start_ - step.afterUs);
    lateUs_.store(std::max(lateUs_.load(), late));
    // The event has the time of this call and not the time when it was due, so
    // a late timer does not count as a slow application.
    events_[at] = {.timeUs = now, .button = step.button, .kind = step.kind};
    ++at;
  }
  if (at == first) {
    return false;
  }
  ready_.store(at);
  if (at == count_) {
    armed_.store(false);
  }
  return true;
}

bool TimedInput::Next(core::InputEvent& event) noexcept {
  if (taken_ == ready_.load()) {
    return false;
  }
  event = events_[taken_++];
  return true;
}

}  // namespace bn::checks
