#pragma once

#include <cstdint>
#include <deque>

#include "core/input.h"

namespace bn::test {

// Buttons and a touch screen that the test operates.
class FakeInput final : public core::Input {
 public:
  [[nodiscard]] bool Start() noexcept override {
    started = true;
    return present;
  }

  [[nodiscard]] bool Pending() const noexcept override { return !events.empty(); }
  [[nodiscard]] bool Next(core::InputEvent& event) noexcept override {
    if (events.empty()) {
      return false;
    }
    event = events.front();
    events.pop_front();
    return true;
  }

  void TakeTouches() noexcept override { takesTouches = true; }

  [[nodiscard]] core::InputStats Stats() noexcept override {
    const core::InputStats now = stats;
    stats.longestGapUs = 0;  // Reset when read, as a port does.
    return now;
  }

  void Press(core::Button button, std::uint64_t timeUs) {
    events.push_back({.timeUs = timeUs, .button = button, .kind = core::InputEventKind::kPress});
  }
  // Queues a press of `button` at `timeUs` and, at the same time, its hold.
  void PressAndHold(core::Button button, std::uint64_t timeUs) {
    Press(button, timeUs);
    events.push_back({.timeUs = timeUs, .button = button, .kind = core::InputEventKind::kHold});
  }
  // Queues a touch that begins at `across` and `down`, in thousandths of the
  // page.
  void Touch(std::uint16_t across, std::uint16_t down, std::uint64_t timeUs) {
    events.push_back({.timeUs = timeUs,
                      .button = core::Button::kConfirm,
                      .kind = core::InputEventKind::kTouch,
                      .across = across,
                      .down = down});
  }
  // Queues a move of the last touch to `across` and `down`, or its end there.
  void Move(std::uint16_t across, std::uint16_t down, std::uint64_t timeUs) {
    events.push_back({.timeUs = timeUs,
                      .button = core::Button::kConfirm,
                      .kind = core::InputEventKind::kTouchMove,
                      .across = across,
                      .down = down});
  }
  void Lift(std::uint16_t across, std::uint16_t down, std::uint64_t timeUs) {
    events.push_back({.timeUs = timeUs,
                      .button = core::Button::kConfirm,
                      .kind = core::InputEventKind::kTouchLift,
                      .across = across,
                      .down = down});
  }
  void Release(core::Button button, std::uint64_t timeUs) {
    events.push_back({.timeUs = timeUs, .button = button, .kind = core::InputEventKind::kRelease});
  }

  bool present = true;
  bool started = false;
  bool takesTouches = false;  // The application called TakeTouches(). The fake returns touches either way.
  core::InputStats stats;
  std::deque<core::InputEvent> events;
};

}  // namespace bn::test
