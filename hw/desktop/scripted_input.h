#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "core/clock.h"
#include "core/input.h"
#include "hw/touch_gate.h"

// The desktop's stand-in for the buttons.

namespace bn::hw {

// Plays button presses from a script: "2000:down,2600:down,4000:confirm"
// presses Down two seconds after Start(), Down again at 2.6 s and Confirm at
// 4 s. A third field is how long the button is held, in milliseconds
// ("5000:power:1500"); without it a press lasts 80 ms. The names are back,
// confirm, left, right, up, down and power. A press held for 600 ms or more
// also produces a hold event, as on a device.
//
// On a device with a touch panel, "touch/ACROSS/DOWN" in place of a button's
// name is a finger that lands on the page in reading orientation, ACROSS
// and DOWN thousandths of the way across and down it: "3000:touch/800/500"
// is a touch event there (core::InputEventKind::kTouch), which the book
// viewer takes as the next page, and a lift event there 80 ms later, or as
// many milliseconds later as a third field gives.
// "drag/ACROSS/DOWN/ACROSS/DOWN" is a finger that lands at the first place
// and slides in a straight line to the second, where it lifts: a move event
// every kDragStepUs along the way, the last of them at the second place
// when the finger lifts, 400 ms after it landed or as many milliseconds as
// a third field gives. As on a device, the application sees no finger until
// it has called TakeTouches(), nor one that was down by then.
class ScriptedInput final : public core::Input {
 public:
  static constexpr std::uint64_t kDefaultPressUs = 80'000;
  static constexpr std::uint64_t kDefaultDragUs = 400'000;
  static constexpr std::uint64_t kDragStepUs = 20'000;
  static constexpr std::uint64_t kHoldUs = core::kHoldUs;

  // Skips the entries of `script` that cannot be parsed, which Problems()
  // lists. Parses a touch or a drag only if `touch` is true, for a device
  // with a touch panel.
  ScriptedInput(core::Clock& clock, std::string_view script, bool touch = false);

  [[nodiscard]] bool Start() noexcept override;
  [[nodiscard]] bool Pending() const noexcept override {
    return started_ && next_ < events_.size() && events_[next_].timeUs <= clock_.NowUs();
  }
  [[nodiscard]] bool Next(core::InputEvent& event) noexcept override;
  void TakeTouches() noexcept override { gate_.Open(); }

  // The entries of the script that were not understood.
  const std::vector<std::string>& Problems() const noexcept { return problems_; }

 private:
  core::Clock& clock_;
  std::vector<core::InputEvent> events_;  // In time order; times are relative to Start() until it is called.
  std::vector<std::string> problems_;
  std::size_t next_ = 0;
  bool started_ = false;
  TouchGate gate_;
};

}  // namespace bn::hw
