#pragma once

#include <array>
#include <cstdint>
#include <optional>

#include "core/input.h"
#include "hw/touch_turns.h"

// A touch panel that covers the page and, below it, three keys drawn on the
// glass: Home, Previous and Next, as on the two Metalio boards. The touch
// controller reports a finger on a drawn key as that key's own point, which
// lies outside the page.

namespace bn::hw {

// A key drawn on the glass: the point at which the controller reports it,
// and the button it stands for.
struct DrawnKey {
  std::uint16_t x = 0;
  std::uint16_t y = 0;
  core::Button button = core::Button::kBack;
};

// What a board states about its touch panel.
struct DrawnKeyLayout {
  // How the panel's axes lie against the page; a report beyond its yMax is
  // below the page.
  TouchFrame frame;
  // A report within this distance of a key's point, across and down, is on
  // that key.
  std::uint16_t reach = 0;
  std::array<DrawnKey, 3> keys;
};

// A contact belongs to the page or to one drawn key until it lifts.
// Reports below the page must never become moves to the page's bottom edge.
//
// Not for use from two tasks at once.
class DrawnKeyTouch {
 public:
  // `layout` must outlive the object.
  explicit constexpr DrawnKeyTouch(const DrawnKeyLayout& layout) noexcept : layout_(layout) {}

  bool IsDown() const noexcept { return down_; }
  // The drawn key that the finger landed on, while it stays down.
  std::optional<core::Button> Key() const noexcept { return key_; }

  // Reports that the finger is at (x, y) at `now`. Returns the event for
  // the screen, if the finger is on the page and there is one.
  [[nodiscard]] std::optional<core::InputEvent> Down(std::uint16_t x, std::uint16_t y, std::uint64_t now) noexcept {
    if (!down_) {
      down_ = true;
      key_ = KeyAt(x, y);
    } else if (!trail_.IsDown()) {
      return std::nullopt;
    }
    if (y > layout_.frame.yMax) {
      return std::nullopt;
    }
    return trail_.Down(PlaceOnPage(x, y, layout_.frame), now);
  }

  // Reports that the finger has lifted at `now`. Returns the lift for the
  // screen, if the finger was on the page.
  [[nodiscard]] std::optional<core::InputEvent> Lift(std::uint64_t now) noexcept {
    down_ = false;
    key_.reset();
    return trail_.Lift(now);
  }

 private:
  bool Near(std::uint16_t value, std::uint16_t point) const noexcept {
    return value + layout_.reach >= point && value <= point + layout_.reach;
  }

  // The drawn key at (x, y), if there is one.
  std::optional<core::Button> KeyAt(std::uint16_t x, std::uint16_t y) const noexcept {
    for (const DrawnKey& key : layout_.keys) {
      if (Near(x, key.x) && Near(y, key.y)) {
        return key.button;
      }
    }
    return std::nullopt;
  }

  const DrawnKeyLayout& layout_;
  TouchTrail trail_;
  bool down_ = false;
  std::optional<core::Button> key_;
};

}  // namespace bn::hw
