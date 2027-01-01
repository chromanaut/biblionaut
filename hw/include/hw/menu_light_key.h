#pragma once

#include <cstdint>
#include <optional>

#include "core/input.h"

namespace bn::hw {

// A key that opens the book menu on a short press and toggles the front light
// on a hold (docs/panel-and-buttons.md, Front light shortcuts). It reports the
// press as kBezelTap and the hold as kBezelHold. A hold counts even if the
// release is the first reading after core::kHoldUs. Without a light, every
// press opens the menu on release.
class MenuLightKey {
 public:
  // Returns the event that a reading at `now` completes, if any.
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
  // Ignores the key until the reader releases it.
  void Cancel() noexcept { state_ = State::kConsumed; }

 private:
  enum class State : std::uint8_t { kUp, kPressed, kConsumed };
  State state_ = State::kUp;
  std::uint64_t pressedUs_ = 0;
};

}  // namespace bn::hw
