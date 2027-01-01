#pragma once

#include <cstdint>
#include <optional>

#include "core/input.h"
#include "hw/menu_light_key.h"

namespace bn::hw {

// A menu key on its own pin, as BOOT is on the two Metalio boards. It opens the
// menu and toggles the light as MenuLightKey does. It debounces the key with
// two matching readings, and ignores a press that began before the device
// started.
class DebouncedMenuKey {
 public:
  explicit DebouncedMenuKey(bool hasLight) noexcept : hasLight_(hasLight) { key_.Cancel(); }

  // Returns the event that a reading at `now` completes, if any.
  [[nodiscard]] std::optional<core::InputEvent> Read(bool down, std::uint64_t now) noexcept {
    if (down != candidate_) {
      candidate_ = down;
      changedUs_ = now;
      return std::nullopt;
    }
    // Give each edge the time of the first of its two readings. While the key
    // stays down, use the current time, to detect the hold.
    return key_.Read(down, down != key_.IsDown() ? changedUs_ : now, hasLight_);
  }

  // Returns whether the key is down or changing, so that the readings must
  // continue. Stays true until two readings have shown the key up.
  [[nodiscard]] bool Following() const noexcept { return candidate_.value_or(true) || key_.IsDown(); }

 private:
  MenuLightKey key_;
  bool hasLight_;
  std::optional<bool> candidate_;
  std::uint64_t changedUs_ = 0;
};

}  // namespace bn::hw
