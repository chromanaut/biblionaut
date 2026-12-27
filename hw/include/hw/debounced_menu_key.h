#pragma once

#include <cstdint>
#include <optional>

#include "core/input.h"
#include "hw/menu_light_key.h"

namespace bn::hw {

// A menu key on a pin of its own, as BOOT is on the two Metalio boards. Like
// the other mechanical buttons it needs two matching readings, and a press
// already down at startup does nothing. A short press opens the menu; on a
// board with a light, a hold toggles the light (hw/menu_light_key.h).
class DebouncedMenuKey {
 public:
  explicit DebouncedMenuKey(bool hasLight) noexcept : hasLight_(hasLight) { key_.Cancel(); }

  // Takes a reading of the key at `now`, and returns the event it completes,
  // if any.
  [[nodiscard]] std::optional<core::InputEvent> Read(bool down, std::uint64_t now) noexcept {
    if (down != candidate_) {
      candidate_ = down;
      changedUs_ = now;
      return std::nullopt;
    }
    // Date each edge from the first reading of the pair. While the key
    // stays down, use the current reading to detect the hold.
    return key_.Read(down, down != key_.IsDown() ? changedUs_ : now, hasLight_);
  }

  // Whether the key is down or changing, so that its next readings must come
  // soon. True until it has been seen up twice.
  [[nodiscard]] bool Following() const noexcept { return candidate_.value_or(true) || key_.IsDown(); }

 private:
  MenuLightKey key_;
  bool hasLight_;
  std::optional<bool> candidate_;
  std::uint64_t changedUs_ = 0;
};

}  // namespace bn::hw
