#pragma once

#include <cstdint>
#include <optional>

#include "core/input.h"

namespace bn::hw {

// A short press opens the menu on release. A hold toggles the light once,
// even if the first report after the threshold is the release itself.
// Without a light, every clean press opens the menu on release.
class MenuLightKey {
 public:
  [[nodiscard]] std::optional<core::InputEvent> Read(bool down, std::uint64_t now, bool hasLight = true) noexcept {
    if (state_ == State::kUp && down) {
      state_ = State::kPressed;
      pressedUs_ = now;
    }
    if (state_ == State::kPressed) {
      const bool held = hasLight && now - pressedUs_ >= core::kHoldUs;
      if (held || !down) {
        state_ = down ? State::kConsumed : State::kUp;
        using enum core::InputEventKind;
        return core::InputEvent{.timeUs = now, .kind = held ? kBezelHold : kBezelTap};
      }
    } else if (!down) {
      state_ = State::kUp;
    }
    return std::nullopt;
  }

  bool IsDown() const noexcept { return state_ != State::kUp; }
  // Ignore an ambiguous contact until the controller reports a release.
  void Cancel() noexcept { state_ = State::kConsumed; }

 private:
  enum class State : std::uint8_t { kUp, kPressed, kConsumed };
  State state_ = State::kUp;
  std::uint64_t pressedUs_ = 0;
};

}  // namespace bn::hw
