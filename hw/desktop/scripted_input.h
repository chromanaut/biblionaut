#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "core/clock.h"
#include "core/input.h"
#include "hw/touch_gate.h"

// The desktop's replacement for the buttons.

namespace bn::hw {

// Plays input events from a script of entries MILLISECONDS:BUTTON, separated by
// commas: "2000:down,2600:down,4000:confirm" presses Down 2 s and 2.6 s after
// Start(), and Confirm after 4 s. The names are back, confirm, left, right, up,
// down, and power. A third field sets how long the button is held
// ("5000:power:1500"), which is otherwise kDefaultPressUs. A press of kHoldUs
// or longer also produces a hold event.
//
// On a device with a touch panel, a finger can replace the button:
//
//   - "touch/ACROSS/DOWN" touches the page at a place in thousandths across and
//     down it, in reading orientation, and lifts there after kDefaultPressUs.
//   - "drag/ACROSS/DOWN/ACROSS/DOWN" touches the first place and slides in a
//     straight line to the second, with a move event every kDragStepUs, and
//     lifts there after kDefaultDragUs.
//
// For these entries too, a third field replaces the default time. As on a
// device, the application receives no finger that landed before it called
// TakeTouches(). docs/panel-and-buttons.md (Desktop simulation) has examples.
class ScriptedInput final : public core::Input {
 public:
  static constexpr std::uint64_t kDefaultPressUs = 80'000;
  static constexpr std::uint64_t kDefaultDragUs = 400'000;
  static constexpr std::uint64_t kDragStepUs = 20'000;
  static constexpr std::uint64_t kHoldUs = core::kHoldUs;

  // Skips the entries of `script` that it cannot parse, which Problems() lists.
  // Parses a touch or a drag only if `touch` is true, for a device with a touch
  // panel.
  ScriptedInput(core::Clock& clock, std::string_view script, bool touch = false);

  [[nodiscard]] bool Start() noexcept override;
  [[nodiscard]] bool Pending() const noexcept override {
    return started_ && next_ < events_.size() && events_[next_].timeUs <= clock_.NowUs();
  }
  [[nodiscard]] bool Next(core::InputEvent& event) noexcept override;
  void TakeTouches() noexcept override { gate_.Open(); }

  // Returns the entries of the script that the constructor could not parse.
  const std::vector<std::string>& Problems() const noexcept { return problems_; }

 private:
  core::Clock& clock_;
  std::vector<core::InputEvent> events_;  // In time order. The times are relative until Start() makes them absolute.
  std::vector<std::string> problems_;
  std::size_t next_ = 0;
  bool started_ = false;
  TouchGate gate_;
};

}  // namespace bn::hw
