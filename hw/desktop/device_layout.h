#pragma once

#include <array>
#include <cstddef>
#include <optional>
#include <span>

#include "core/display.h"
#include "core/input.h"
#include "desktop/device_profile.h"
#include "desktop/panel_view.h"
#include "hw/touch_turns.h"

// A device as the desktop's window draws it: the panel, and the buttons around
// it at the places that its DeviceProfile states.

namespace bn::hw {

// A rectangle in the window, in the layout's units. x increases to the right,
// and y down.
struct Rect {
  int x = 0;
  int y = 0;
  int width = 0;
  int height = 0;

  bool Contains(float px, float py) const noexcept {
    return px >= static_cast<float>(x) && px < static_cast<float>(x + width) && py >= static_cast<float>(y) &&
           py < static_cast<float>(y + height);
  }
};

struct ButtonPlace {
  core::Button button = core::Button::kBack;
  const char* label = "";
  Rect rect;
};

// The places of the panel and the buttons in the window. The layout shows the
// device in reading orientation. Along each edge that has buttons, a strip
// holds them at the places that the profile states. A button at several spots
// appears at each of them. In the panel's own orientation, the layout is the
// same, turned back as a whole.
//
// For example, an X4 in reading orientation has four buttons in a row under the
// panel, and three down its right edge. In the panel's own orientation, a
// quarter-turn counterclockwise, the row runs down the right edge with Back at
// the bottom, and the three are along the top with Power on the left.
//
// One unit is a pixel of the panel. A strip is deep enough for a label of seven
// 8 by 8 letters across it. A label therefore fits in either orientation if the
// button is long enough for the label along the edge.
class DeviceLayout {
 public:
  // `device` must outlive this object.
  DeviceLayout(const DeviceProfile& device, ViewTurn turn) noexcept;

  // Returns the size of the whole layout, including the device's edges.
  core::DisplaySize Size() const noexcept { return size_; }
  // Returns the place of the panel's picture, which has the size that
  // PanelView::Size() returns for the same turn.
  Rect Panel() const noexcept { return panel_; }
  // Returns every place of a button, in the profile's order. A button at
  // several spots has a place for each.
  std::span<const ButtonPlace> Places() const noexcept { return std::span(places_).first(count_); }
  // Returns whether the device has `button`.
  bool Has(core::Button button) const noexcept;
  // Returns the button at a point, or nothing if none is there.
  std::optional<core::Button> ButtonAt(float x, float y) const noexcept;
  // Converts a point on the panel to a place on the page in reading
  // orientation, in thousandths across and down the page, for either
  // orientation of the layout. If the point is not on the panel, returns
  // nothing, or, with `nearest`, the nearest place on the panel.
  std::optional<PagePlace> PlaceAt(float x, float y, bool nearest = false) const noexcept;

 private:
  core::DisplaySize size_{};
  Rect panel_;
  // Quarter-turns clockwise from the page in reading orientation to the layout.
  unsigned turns_ = 0;
  std::array<ButtonPlace, kMaxButtonSpots> places_{};
  std::size_t count_ = 0;
};

}  // namespace bn::hw
