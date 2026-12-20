#pragma once

#include <cstdint>
#include <optional>

#include "core/input.h"
#include "hw/menu_light_key.h"

namespace bn::hw {

// GPIO61 is active low. Like the other mechanical buttons it needs two
// matching readings, and a press already down at startup does nothing.
class MetalioMenuKey {
 public:
  MetalioMenuKey() noexcept { key_.Cancel(); }

  [[nodiscard]] std::optional<core::InputEvent> Read(bool down, std::uint64_t now) noexcept {
    if (down != candidate_) {
      candidate_ = down;
      changedUs_ = now;
      return std::nullopt;
    }
    // Date each edge from the first reading of the pair. While the key
    // stays down, use the current reading to detect the hold.
    return key_.Read(down, down != key_.IsDown() ? changedUs_ : now);
  }

 private:
  MenuLightKey key_;
  std::optional<bool> candidate_;
  std::uint64_t changedUs_ = 0;
};

}  // namespace bn::hw
