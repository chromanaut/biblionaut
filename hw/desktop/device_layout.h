#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

#include "core/display.h"
#include "core/input.h"
#include "desktop/device_profile.h"
#include "desktop/panel_view.h"
#include "hw/touch_turns.h"

// A device as a desktop window draws it: the panel, and the buttons around
// it where its DeviceProfile places them.

namespace bn::hw {

// A rectangle in the window, in its units: x to the right, y down.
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

// Where things are. The layout shows the device held in reading
// orientation: the panel turned by the profile's ReadingTurn, with a strip
// along each edge that has buttons, and the buttons in the strip where the
// profile places them. A button at several spots appears at each of them. In
// the panel's own orientation, the whole layout is turned back by the same
// amount.
// An X4 held for reading has four buttons in a row under the panel and three
// down its right edge. Turned to the panel's own orientation, a quarter-turn
// counterclockwise, the row runs down the right edge with Back at the
// bottom, and the three run along the top with Power on the left.
//
// The layout is in units of the panel's pixels, the units in which the
// window draws everything. A strip is deep enough for a label of seven 8 by
// 8 letters across it, so a button has room for its label whichever way the
// layout is turned, provided the button is long enough for its label along
// the edge.
class DeviceLayout {
 public:
  // `device` must stay alive as long as this does.
  DeviceLayout(const DeviceProfile& device, ViewTurn turn) noexcept;

  // The size of the whole layout, including the device's edges.
  core::DisplaySize Size() const noexcept { return size_; }
  // Where the panel's picture goes, which is PanelView::Size() for the same
  // turn.
  Rect Panel() const noexcept { return panel_; }
  // Every place where a button is, in the profile's order. A button at
  // several spots appears once for each spot.
  std::span<const ButtonPlace> Places() const noexcept { return std::span(places_).first(count_); }
  // Whether the device has `button`.
  bool Has(core::Button button) const noexcept;
  // The button at a point, if there is one there.
  std::optional<core::Button> ButtonAt(float x, float y) const noexcept;
  // Where a point on the panel falls on the page in reading orientation, in
  // thousandths across and down the page, whichever way the layout is
  // turned. Returns nothing if the point is not on the panel, or with
  // `nearest`, the place on the panel nearest to it.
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
