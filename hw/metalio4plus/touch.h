#pragma once

#include <array>
#include <cstdint>
#include <optional>

#include "core/input.h"
#include "hw/touch_turns.h"

namespace bn::hw {

// A contact belongs to the page or to one drawn key until it lifts.
// Reports below the page must never become moves to the page's bottom edge.
class MetalioTouch {
 public:
  bool IsDown() const noexcept { return down_; }
  std::optional<core::Button> Key() const noexcept { return key_; }

  [[nodiscard]] std::optional<core::InputEvent> Down(std::uint16_t x, std::uint16_t y, std::uint64_t now) noexcept {
    if (!down_) {
      down_ = true;
      key_ = DrawnKeyAt(x, y);
    } else if (!trail_.IsDown()) {
      return std::nullopt;
    }
    if (y > kTouchFrame.yMax) {
      return std::nullopt;
    }
    return trail_.Down(PlaceOnPage(x, y, kTouchFrame), now);
  }

  [[nodiscard]] std::optional<core::InputEvent> Lift(std::uint64_t now) noexcept {
    down_ = false;
    key_.reset();
    return trail_.Lift(now);
  }

 private:
  static constexpr TouchFrame kTouchFrame{
      .xMax = 684, .yMax = 1216, .swap = false, .flipAcross = false, .flipDown = false};
  // The keys drawn below the page, as the maker's firmware finds them: within
  // 30 of a key's point.
  static constexpr std::uint16_t kDrawnKeysY = 1600;
  static constexpr std::uint16_t kDrawnKeyReach = 30;
  struct DrawnKey {
    std::uint16_t x;
    core::Button button;
  };
  static constexpr std::array<DrawnKey, 3> kDrawnKeys = {{
      {.x = 100, .button = core::Button::kBack},  // Home.
      {.x = 200, .button = core::Button::kUp},    // Previous.
      {.x = 300, .button = core::Button::kDown},  // Next.
  }};

  static bool Near(std::uint16_t value, std::uint16_t point) noexcept {
    return value + kDrawnKeyReach >= point && value <= point + kDrawnKeyReach;
  }

  // The drawn key at (x, y), if there is one.
  static std::optional<core::Button> DrawnKeyAt(std::uint16_t x, std::uint16_t y) noexcept {
    if (!Near(y, kDrawnKeysY)) {
      return std::nullopt;
    }
    for (const DrawnKey& key : kDrawnKeys) {
      if (Near(x, key.x)) {
        return key.button;
      }
    }
    return std::nullopt;
  }

  TouchTrail trail_;
  bool down_ = false;
  std::optional<core::Button> key_;
};

}  // namespace bn::hw
