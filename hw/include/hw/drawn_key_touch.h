#pragma once

#include <array>
#include <cstdint>
#include <optional>

#include "core/input.h"
#include "hw/touch_turns.h"

// A touch panel that covers the page and three keys drawn on the glass below
// it: Home, Previous, and Next, as on the two Metalio boards. The controller
// reports a finger on a key as one fixed point, which lies outside the page.

namespace bn::hw {

// A drawn key: the point that the controller reports for it, and its button.
struct DrawnKey {
  std::uint16_t x = 0;
  std::uint16_t y = 0;
  core::Button button = core::Button::kBack;
};

// What a board states about its touch panel.
struct DrawnKeyLayout {
  // Maps the panel's axes to the page. A report past its yMax is below the
  // page.
  TouchFrame frame;
  // A report within this distance of a key's point, in each direction, is on
  // that key.
  std::uint16_t reach = 0;
  std::array<DrawnKey, 3> keys;
};

// Follows a finger on such a panel. A finger belongs to the page, or to the key
// where it landed, until it lifts. So a finger that slides off the page does
// not become a move to the page's bottom edge. One task uses it at a time.
class DrawnKeyTouch {
 public:
  // `layout` must outlive this object.
  explicit constexpr DrawnKeyTouch(const DrawnKeyLayout& layout) noexcept : layout_(layout) {}

  bool IsDown() const noexcept { return down_; }
  // Returns the key where the finger landed, until it lifts.
  std::optional<core::Button> Key() const noexcept { return key_; }

  // Records the finger at (x, y). Returns the event for the screen, if any. A
  // finger below the page has none.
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

  // Records that the finger has lifted. Returns the event for the screen, if
  // the finger landed on the page.
  [[nodiscard]] std::optional<core::InputEvent> Lift(std::uint64_t now) noexcept {
    down_ = false;
    key_.reset();
    return trail_.Lift(now);
  }

 private:
  bool Near(std::uint16_t value, std::uint16_t point) const noexcept {
    return value + layout_.reach >= point && value <= point + layout_.reach;
  }

  // Returns the key at (x, y), if there is one.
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
