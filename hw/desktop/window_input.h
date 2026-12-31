#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

#include "core/clock.h"
#include "core/input.h"
#include "hw/touch_gate.h"

// The desktop's buttons when it has a window: keys on the keyboard, clicks
// on the buttons drawn in the window, and, on a device with a touch panel,
// clicks and drags on the page.

namespace bn::hw {

// Buttons from the window, and from a script alongside them
// (ScriptedInput), so that presses at set times and presses by hand can be
// mixed.
//
// The window reports the set of buttons that the keys and the mouse together
// hold down, whenever that set changes. The set passes through an
// InputSampler, as a reading of the buttons does on a device, so this class
// reports a press, a hold and a release as a device does. Nothing in a
// window bounces, so the sampler accepts a change at the first reading that
// shows it. This class does not merge the window and the script into one
// state of the buttons: a key held while the script presses the same button
// produces the events of both.
//
// Not for use from two tasks at once.
class WindowInput final : public core::Input {
 public:
  // The most events from the window that this class queues for Next(). It
  // drops any more. The limit is far more than anyone presses between two
  // turns of the application.
  static constexpr std::size_t kQueued = 64;

  WindowInput(core::Clock& clock, core::Input& script) noexcept;

  // Records that `down` is held in the window from `timeUs`, in the clock's
  // time. A time earlier than the latest time given counts as that latest
  // time, so events never go back in time. Ignores calls before Start().
  void Hold(core::ButtonSet down, std::uint64_t timeUs) noexcept;
  // Records a finger's event (core::IsFinger()) at its time, after whatever
  // the buttons held before it did. A time earlier than the latest given
  // counts as that latest time, as for Hold(). Ignores calls before Start(),
  // and, as a device does, any finger that landed before TakeTouches().
  void Finger(const core::InputEvent& event) noexcept;

  // Starts the script as well. Each call begins a new run of the
  // application, as a device's start does: the events the last run did not
  // take are lost, the new run has been told of no button, and a button
  // held across the start counts as pressed before it (core::InputSampler),
  // so that Power held to wake the device neither presses nor holds anything
  // in the new run.
  [[nodiscard]] bool Start() noexcept override;
  [[nodiscard]] bool Pending() const noexcept override { return count_ != 0 || scripted_ || script_.Pending(); }
  // Returns the oldest event from either the window or the script.
  [[nodiscard]] bool Next(core::InputEvent& event) noexcept override;
  void TakeTouches() noexcept override;

  // The buttons that the events returned so far leave down, from either
  // source: the buttons the application has been told are held.
  core::ButtonSet Told() const noexcept { return told_; }

 private:
  void Read(std::uint64_t timeUs) noexcept;
  void Queue(const core::InputEvent& event) noexcept;
  void Tell(const core::InputEvent& event) noexcept;

  core::Clock& clock_;
  core::Input& script_;
  // How many readings in a row must agree (above).
  static constexpr std::uint8_t kAgreeingReadings = 1;

  core::InputSampler sampler_{kAgreeingReadings};
  core::ButtonSet down_ = 0;
  core::ButtonSet told_ = 0;
  std::uint64_t lastUs_ = 0;
  std::array<core::InputEvent, kQueued> queue_{};
  std::size_t first_ = 0;
  std::size_t count_ = 0;
  std::optional<core::InputEvent> scripted_;  // The script's next event, already taken from the script.
  bool started_ = false;
  TouchGate gate_;
};

}  // namespace bn::hw
