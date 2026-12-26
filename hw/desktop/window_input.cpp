#include "desktop/window_input.h"

#include <algorithm>

namespace bn::hw {

WindowInput::WindowInput(core::Clock& clock, core::Input& script) noexcept : clock_(clock), script_(script) {}

void WindowInput::Hold(core::ButtonSet down, std::uint64_t timeUs) noexcept {
  if (!started_) {
    return;
  }
  down_ = down;
  Read(timeUs);
}

void WindowInput::Read(std::uint64_t timeUs) noexcept {
  // The sampler needs readings in time order, because it computes a hold
  // from the time of the press.
  lastUs_ = std::max(lastUs_, timeUs);
  for (const core::InputEvent& event : sampler_.Sample(down_, lastUs_)) {
    Queue(event);
  }
}

void WindowInput::Queue(const core::InputEvent& event) noexcept {
  if (count_ < queue_.size()) {
    queue_[(first_ + count_) % queue_.size()] = event;
    ++count_;
  }
}

void WindowInput::Finger(const core::InputEvent& event) noexcept {
  if (!started_) {
    return;
  }
  Read(event.timeUs);
  if (!gate_.Takes(core::IsFingerDown(event.kind))) {
    return;
  }
  core::InputEvent queued = event;
  queued.timeUs = lastUs_;
  Queue(queued);
}

bool WindowInput::Start() noexcept {
  started_ = true;
  lastUs_ = std::max(lastUs_, clock_.NowUs());
  sampler_ = core::InputSampler{kAgreeingReadings};
  first_ = 0;
  count_ = 0;
  told_ = 0;
  gate_.Close();
  // The new sampler settles on the buttons held now: none at the first
  // start, since Hold() ignores the window until then, so the first key
  // pressed is a press.
  Read(lastUs_);
  return script_.Start();
}

void WindowInput::TakeTouches() noexcept {
  gate_.Open();
  script_.TakeTouches();
}

bool WindowInput::Next(core::InputEvent& event) noexcept {
  if (!started_) {
    return false;
  }
  // Reads the buttons now, in case one has been down long enough to be held.
  Read(clock_.NowUs());
  if (!scripted_) {
    core::InputEvent fromScript{};
    if (script_.Next(fromScript)) {
      scripted_ = fromScript;
    }
  }
  if (count_ > 0 && (!scripted_ || queue_[first_].timeUs <= scripted_->timeUs)) {
    event = queue_[first_];
    first_ = (first_ + 1) % queue_.size();
    --count_;
    Tell(event);
    return true;
  }
  if (scripted_) {
    event = *scripted_;
    scripted_.reset();
    Tell(event);
    return true;
  }
  return false;
}

void WindowInput::Tell(const core::InputEvent& event) noexcept {
  const unsigned bit = core::ButtonBit(event.button);
  if (event.kind == core::InputEventKind::kPress) {
    told_ = static_cast<core::ButtonSet>(told_ | bit);
  } else if (event.kind == core::InputEventKind::kRelease) {
    told_ = static_cast<core::ButtonSet>(told_ & ~bit);
  }
}

}  // namespace bn::hw
