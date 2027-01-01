#include "desktop/device_layout.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <utility>

namespace bn::hw {

namespace {

// In order: the width of an edge without buttons, the gap between the panel and
// a strip of buttons, the depth of a strip, and the inset of a button in its
// strip. A button is therefore 60 deep across its strip, and the label
// "Confirm" needs 56.
constexpr int kEdge = 16;
constexpr int kGap = 8;
constexpr int kStrip = 72;
constexpr int kInset = 6;

// Returns `rect`, inside an area `height` high, turned a quarter-turn
// clockwise together with that area.
Rect TurnedClockwise(const Rect& rect, int height) {
  return Rect{.x = height - rect.y - rect.height, .y = rect.x, .width = rect.height, .height = rect.width};
}

}  // namespace

DeviceLayout::DeviceLayout(const DeviceProfile& device, ViewTurn turn) noexcept {
  // Lays out the device held for reading, with the panel turned to match.
  const bool sideways = unsigned{std::to_underlying(device.turn)} % 2 == 1;
  const int width = sideways ? device.panel.height : device.panel.width;
  const int height = sideways ? device.panel.width : device.panel.height;
  std::array<bool, 4> hasStrip{};
  for (const ButtonSpot& spot : device.buttons) {
    hasStrip[std::to_underlying(spot.edge)] = true;
  }
  const auto beside = [&hasStrip](Edge edge) { return hasStrip[std::to_underlying(edge)] ? kGap + kStrip : kEdge; };
  const int left = beside(Edge::kLeft);
  const int top = beside(Edge::kTop);
  int across = left + width + beside(Edge::kRight);
  int down = top + height + beside(Edge::kBottom);
  panel_ = Rect{.x = left, .y = top, .width = width, .height = height};

  constexpr int kDeep = kStrip - (2 * kInset);
  for (const ButtonSpot& spot : device.buttons) {
    if (count_ == places_.size()) {
      break;
    }
    Rect rect;
    switch (spot.edge) {
      case Edge::kTop:
        rect = Rect{.x = left + spot.start, .y = kInset, .width = spot.length, .height = kDeep};
        break;
      case Edge::kBottom:
        rect = Rect{.x = left + spot.start, .y = top + height + kGap + kInset, .width = spot.length, .height = kDeep};
        break;
      case Edge::kLeft:
        rect = Rect{.x = kInset, .y = top + spot.start, .width = kDeep, .height = spot.length};
        break;
      case Edge::kRight:
        rect = Rect{.x = left + width + kGap + kInset, .y = top + spot.start, .width = kDeep, .height = spot.length};
        break;
    }
    places_[count_++] = ButtonPlace{.button = spot.button, .label = spot.label, .rect = rect};
  }

  if (turn == ViewTurn::kAsPanel) {
    // Turn the layout back to the panel's own orientation. The reading turn and
    // this turn together make a whole turn.
    const unsigned turns = (4 - unsigned{std::to_underlying(device.turn)}) % 4;
    turns_ = turns;
    for (unsigned i = 0; i < turns; ++i) {
      panel_ = TurnedClockwise(panel_, down);
      for (ButtonPlace& place : std::span(places_).first(count_)) {
        place.rect = TurnedClockwise(place.rect, down);
      }
      std::swap(across, down);
    }
  }
  size_ = core::DisplaySize{.width = static_cast<std::uint16_t>(across), .height = static_cast<std::uint16_t>(down)};
}

bool DeviceLayout::Has(core::Button button) const noexcept {
  for (const ButtonPlace& place : Places()) {
    if (place.button == button) {
      return true;
    }
  }
  return false;
}

std::optional<core::Button> DeviceLayout::ButtonAt(float x, float y) const noexcept {
  for (const ButtonPlace& place : Places()) {
    if (place.rect.Contains(x, y)) {
      return place.button;
    }
  }
  return std::nullopt;
}

std::optional<PagePlace> DeviceLayout::PlaceAt(float x, float y, bool nearest) const noexcept {
  if (!nearest && !panel_.Contains(x, y)) {
    return std::nullopt;
  }
  // The point's place across and down the panel in the layout, from 0 to 1.
  float across = (x - static_cast<float>(panel_.x)) / static_cast<float>(panel_.width);
  float down = (y - static_cast<float>(panel_.y)) / static_cast<float>(panel_.height);
  // Turn the point back to the page in reading orientation, a quarter-turn
  // counterclockwise at a time. Each quarter-turn exchanges the two
  // coordinates, and the new distance down is measured from the old right edge.
  for (unsigned i = 0; i < turns_; ++i) {
    const float before = across;
    across = down;
    down = 1.0F - before;
  }
  const auto thousandths = [](float along) {
    return static_cast<std::uint16_t>(std::clamp(along * 1000.0F, 0.0F, 1000.0F));
  };
  return PagePlace{.across = thousandths(across), .down = thousandths(down)};
}

}  // namespace bn::hw
