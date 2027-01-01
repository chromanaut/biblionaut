#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

#include "core/clock.h"
#include "core/input.h"
#include "hw/touch_gate.h"

// The desktop's input when it has a window: keys on the keyboard, clicks on the
// buttons that the window draws, and, on a device with a touch panel, clicks
// and drags on the page.

namespace bn::hw {

// Merges input from the window with input from a script (ScriptedInput), so
// that a run can combine presses by hand with presses at set times.
//
// The window reports the set of buttons that the keys and the mouse hold down,
// each time that set changes. An InputSampler turns the sets into press, hold,
// and release events, as on a device. A window's buttons do not bounce, so the
// sampler accepts each change at the first reading.
//
// The window and the script do not share one state of the buttons. If a key and
// the script press the same button at the same time, the application receives
// the events of both.
//
// Used by one task at a time.
class WindowInput final : public core::Input {
 public:
  // The most window events that this class can queue for Next(). It drops an event
  // that arrives while the queue is full. Nobody can produce nearly as many events
  // between two turns of the application.
  static constexpr std::size_t kQueued = 64;

  WindowInput(core::Clock& clock, core::Input& script) noexcept;

  // Records that the window holds down `down` from `timeUs`, in the clock's
  // time. If `timeUs` is earlier than the latest time recorded, that latest
  // time replaces it, so that events stay in time order. Ignores calls before
  // Start().
  void Hold(core::ButtonSet down, std::uint64_t timeUs) noexcept;
  // Records a finger's event (core::IsFinger()), after the events of the
  // buttons up to its time. Treats an early time as Hold() does. Ignores calls
  // before Start() and, as on a device, a finger that landed before
  // TakeTouches().
  void Finger(const core::InputEvent& event) noexcept;

  // Begins a new run of the application, as a device's start does, and starts
  // the script too. Discards the window's events that the last run did not
  // read. A button that is held during the call counts as pressed before it
  // (core::InputSampler). So Power, held to wake the device, produces no press
  // and no hold in the new run.
  [[nodiscard]] bool Start() noexcept override;
  [[nodiscard]] bool Pending() const noexcept override { return count_ != 0 || scripted_ || script_.Pending(); }
  // Returns the oldest event of the window and the script.
  [[nodiscard]] bool Next(core::InputEvent& event) noexcept override;
  void TakeTouches() noexcept override;

  // Returns the buttons that are down according to the events that Next() has
  // returned, from either source.
  core::ButtonSet Told() const noexcept { return told_; }

 private:
  void Read(std::uint64_t timeUs) noexcept;
  void Queue(const core::InputEvent& event) noexcept;
  void Tell(const core::InputEvent& event) noexcept;

  core::Clock& clock_;
  core::Input& script_;
  // The number of readings in a row that must agree.
  static constexpr std::uint8_t kAgreeingReadings = 1;

  core::InputSampler sampler_{kAgreeingReadings};
  core::ButtonSet down_ = 0;
  core::ButtonSet told_ = 0;
  std::uint64_t lastUs_ = 0;
  std::array<core::InputEvent, kQueued> queue_{};
  std::size_t first_ = 0;
  std::size_t count_ = 0;
  std::optional<core::InputEvent> scripted_;  // The script's next event, which Next() has already read.
  bool started_ = false;
  TouchGate gate_;
};

}  // namespace bn::hw
