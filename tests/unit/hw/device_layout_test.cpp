#include "desktop/device_layout.h"

#include <gtest/gtest.h>

#include <array>
#include <cstdint>
#include <cstring>
#include <optional>
#include <utility>
#include <vector>

namespace {

using bn::core::Button;
using bn::hw::ButtonPlace;
using bn::hw::ButtonSpot;
using bn::hw::DeviceLayout;
using bn::hw::DeviceProfile;
using bn::hw::Edge;
using bn::hw::PagePlace;
using bn::hw::PanelView;
using bn::hw::ReadingTurn;
using bn::hw::Rect;
using bn::hw::ViewTurn;

// The buttons of a made-up device, one on each edge. The tests hold it in every
// orientation.
constexpr std::array<ButtonSpot, 4> kMadeUpButtons = {{
    {.button = Button::kUp, .label = "Up", .edge = Edge::kTop, .start = 10, .length = 100},
    {.button = Button::kPower, .label = "Power", .edge = Edge::kRight, .start = 150, .length = 100},
    {.button = Button::kConfirm, .label = "Confirm", .edge = Edge::kBottom, .start = 180, .length = 100},
    {.button = Button::kBack, .label = "Back", .edge = Edge::kLeft, .start = 50, .length = 100},
}};

// The buttons of another made-up device, with Up and Down on both sides. The
// two spots of a button share one wire.
constexpr std::array<ButtonSpot, 5> kBothSidesButtons = {{
    {.button = Button::kUp, .label = "Up", .edge = Edge::kLeft, .start = 40, .length = 80},
    {.button = Button::kDown, .label = "Down", .edge = Edge::kLeft, .start = 130, .length = 80},
    {.button = Button::kUp, .label = "Up", .edge = Edge::kRight, .start = 40, .length = 80},
    {.button = Button::kDown, .label = "Down", .edge = Edge::kRight, .start = 130, .length = 80},
    {.button = Button::kConfirm, .label = "Confirm", .edge = Edge::kBottom, .start = 100, .length = 100},
}};

DeviceProfile BothSides(ReadingTurn turn) {
  return DeviceProfile{.name = "both-sides",
                       .panel = {.width = 300, .height = 400},
                       .turn = turn,
                       .times = {.fullRefreshUs = 1'000, .halfRefreshUs = 500, .fastRefreshUs = 100, .powerOffUs = 50},
                       .buttons = kBothSidesButtons};
}

DeviceProfile MadeUp(ReadingTurn turn) {
  return DeviceProfile{.name = "made-up",
                       .panel = {.width = 600, .height = 300},
                       .turn = turn,
                       .times = {.fullRefreshUs = 1'000, .halfRefreshUs = 500, .fastRefreshUs = 100, .powerOffUs = 50},
                       .buttons = kMadeUpButtons};
}

constexpr std::array<ReadingTurn, 4> kTurns = {ReadingTurn::kNone, ReadingTurn::kClockwise, ReadingTurn::kHalf,
                                               ReadingTurn::kAnticlockwise};

// Returns every device that the desktop simulates, and the made-up device in
// each orientation.
std::vector<DeviceProfile> EveryDevice() {
  std::vector<DeviceProfile> devices(bn::hw::Devices().begin(), bn::hw::Devices().end());
  for (const ReadingTurn turn : kTurns) {
    devices.push_back(MadeUp(turn));
  }
  devices.push_back(BothSides(ReadingTurn::kNone));
  devices.push_back(BothSides(ReadingTurn::kAnticlockwise));
  return devices;
}

// Returns the first place of `button`.
const Rect& PlaceOf(const DeviceLayout& layout, Button button) {
  for (const ButtonPlace& place : layout.Places()) {
    if (place.button == button) {
      return place.rect;
    }
  }
  ADD_FAILURE() << "no place for button " << int{std::to_underlying(button)};
  static const Rect kNowhere{};
  return kNowhere;
}

bool Overlap(const Rect& a, const Rect& b) {
  return a.x < b.x + b.width && b.x < a.x + a.width && a.y < b.y + b.height && b.y < a.y + a.height;
}

TEST(DeviceLayout, PlacesTheX4sFourFrontButtonsInARowBelowThePanel) {
  const DeviceLayout layout(bn::hw::X4(), ViewTurn::kAsRead);
  const Rect panel = layout.Panel();
  const Button order[] = {Button::kBack, Button::kConfirm, Button::kLeft, Button::kRight};
  int lastX = -1;
  for (const Button button : order) {
    const Rect& rect = PlaceOf(layout, button);
    EXPECT_GE(rect.y, panel.y + panel.height);
    EXPECT_GT(rect.x, lastX);
    EXPECT_GE(rect.x, panel.x);
    EXPECT_LE(rect.x + rect.width, panel.x + panel.width);
    lastX = rect.x;
  }
}

TEST(DeviceLayout, PlacesTheX4sPowerUpAndDownButtonsAlongTheRightEdge) {
  const DeviceLayout layout(bn::hw::X4(), ViewTurn::kAsRead);
  const Rect panel = layout.Panel();
  const Rect& power = PlaceOf(layout, Button::kPower);
  const Rect& up = PlaceOf(layout, Button::kUp);
  const Rect& down = PlaceOf(layout, Button::kDown);
  for (const Rect* rect : {&power, &up, &down}) {
    EXPECT_GE(rect->x, panel.x + panel.width);
    EXPECT_LE(rect->y + rect->height, panel.y + panel.height);
  }
  EXPECT_LT(power.y + power.height, up.y);
  EXPECT_LT(up.y + up.height, down.y);
}

TEST(DeviceLayout, LaysOutTheX4AtExactSizesAndPositions) {
  const DeviceLayout layout(bn::hw::X4(), ViewTurn::kAsRead);
  EXPECT_EQ(layout.Size().width, 576);
  EXPECT_EQ(layout.Size().height, 896);
  const Rect panel = layout.Panel();
  EXPECT_EQ((std::array{panel.x, panel.y, panel.width, panel.height}), (std::array{16, 16, 480, 800}));
  const std::pair<Button, std::array<int, 4>> expected[] = {
      {Button::kBack, {16, 830, 114, 60}},  {Button::kConfirm, {138, 830, 114, 60}},
      {Button::kLeft, {260, 830, 114, 60}}, {Button::kRight, {382, 830, 114, 60}},
      {Button::kPower, {510, 16, 60, 72}},  {Button::kUp, {510, 282, 60, 96}},
      {Button::kDown, {510, 386, 60, 96}},
  };
  for (const auto& [button, rect] : expected) {
    const Rect& place = PlaceOf(layout, button);
    EXPECT_EQ((std::array{place.x, place.y, place.width, place.height}), rect) << int{std::to_underlying(button)};
  }
}

TEST(DeviceLayout, TurnsTheX4AQuarterTurnCounterclockwiseToThePanelsOwnOrientation) {
  const DeviceLayout read(bn::hw::X4(), ViewTurn::kAsRead);
  const DeviceLayout turned(bn::hw::X4(), ViewTurn::kAsPanel);
  EXPECT_EQ(turned.Size().width, read.Size().height);
  EXPECT_EQ(turned.Size().height, read.Size().width);

  // The row of buttons from below the panel is along the right edge, with Back
  // at the bottom.
  const Rect panel = turned.Panel();
  const Button order[] = {Button::kBack, Button::kConfirm, Button::kLeft, Button::kRight};
  int lastY = turned.Size().height;
  for (const Button button : order) {
    const Rect& rect = PlaceOf(turned, button);
    EXPECT_GE(rect.x, panel.x + panel.width);
    EXPECT_LT(rect.y, lastY);
    lastY = rect.y;
  }
  // The three buttons from the right edge are along the top, with Power on the
  // left.
  const Rect& power = PlaceOf(turned, Button::kPower);
  const Rect& up = PlaceOf(turned, Button::kUp);
  const Rect& down = PlaceOf(turned, Button::kDown);
  for (const Rect* rect : {&power, &up, &down}) {
    EXPECT_LE(rect->y + rect->height, panel.y);
  }
  EXPECT_LT(power.x + power.width, up.x);
  EXPECT_LT(up.x + up.width, down.x);
}

TEST(DeviceLayout, PlacesButtonsOnWhicheverEdgesTheDeviceHasThem) {
  const DeviceLayout layout(MadeUp(ReadingTurn::kNone), ViewTurn::kAsRead);
  const Rect panel = layout.Panel();
  const Rect& top = PlaceOf(layout, Button::kUp);
  const Rect& right = PlaceOf(layout, Button::kPower);
  const Rect& bottom = PlaceOf(layout, Button::kConfirm);
  const Rect& left = PlaceOf(layout, Button::kBack);
  EXPECT_LE(top.y + top.height, panel.y);
  EXPECT_GE(right.x, panel.x + panel.width);
  EXPECT_GE(bottom.y, panel.y + panel.height);
  EXPECT_LE(left.x + left.width, panel.x);
  // The device states each button's distance along its edge, from the panel's
  // left or top.
  EXPECT_EQ(top.x, panel.x + 10);
  EXPECT_EQ(right.y, panel.y + 150);
  EXPECT_EQ(bottom.x, panel.x + 180);
  EXPECT_EQ(left.y, panel.y + 50);
  EXPECT_EQ(top.width, 100);
  EXPECT_EQ(left.height, 100);
}

TEST(DeviceLayout, PlacesAButtonAtEverySpotItIsWiredTo) {
  const DeviceLayout layout(BothSides(ReadingTurn::kNone), ViewTurn::kAsRead);
  ASSERT_EQ(layout.Places().size(), kBothSidesButtons.size());
  const Rect panel = layout.Panel();
  for (const Button button : {Button::kUp, Button::kDown}) {
    std::vector<Rect> places;
    for (const ButtonPlace& place : layout.Places()) {
      if (place.button == button) {
        places.push_back(place.rect);
      }
    }
    ASSERT_EQ(places.size(), 2u) << int{std::to_underlying(button)};
    // One place is on each side of the panel, at the same height.
    EXPECT_LE(places[0].x + places[0].width, panel.x);
    EXPECT_GE(places[1].x, panel.x + panel.width);
    EXPECT_EQ(places[0].y, places[1].y);
    // Both places belong to the same button.
    for (const Rect& rect : places) {
      const float x = static_cast<float>(rect.x) + (static_cast<float>(rect.width) / 2);
      const float y = static_cast<float>(rect.y) + (static_cast<float>(rect.height) / 2);
      EXPECT_EQ(layout.ButtonAt(x, y), std::optional<Button>(button));
    }
    EXPECT_TRUE(layout.Has(button));
  }
  EXPECT_FALSE(layout.Has(Button::kPower));
}

TEST(DeviceLayout, HasOnlyTheButtonsTheDeviceHas) {
  const DeviceLayout layout(MadeUp(ReadingTurn::kNone), ViewTurn::kAsRead);
  EXPECT_EQ(layout.Places().size(), kMadeUpButtons.size());
  EXPECT_TRUE(layout.Has(Button::kUp));
  EXPECT_TRUE(layout.Has(Button::kBack));
  EXPECT_FALSE(layout.Has(Button::kDown));
  EXPECT_FALSE(layout.Has(Button::kLeft));
}

// Turns the point `centre` a quarter-turn counterclockwise, with the area of
// width `width` that contains it.
std::pair<double, double> CentreTurnedAnticlockwise(std::pair<double, double> centre, double width) {
  return {centre.second, width - centre.first};
}

TEST(DeviceLayout, TurnsToThePanelsOwnOrientationByUndoingTheReadingTurn) {
  std::vector<DeviceProfile> devices;
  for (const ReadingTurn turn : kTurns) {
    devices.push_back(MadeUp(turn));
    devices.push_back(BothSides(turn));
  }
  for (const DeviceProfile& device : devices) {
    const ReadingTurn turn = device.turn;
    const DeviceLayout read(device, ViewTurn::kAsRead);
    const DeviceLayout own(device, ViewTurn::kAsPanel);
    EXPECT_EQ(own.Panel().width, device.panel.width) << int{std::to_underlying(turn)};
    EXPECT_EQ(own.Panel().height, device.panel.height) << int{std::to_underlying(turn)};

    // Reading turns the device clockwise. The same number of quarter-turns
    // counterclockwise moves each item's center back to its place in the
    // panel's own orientation.
    const auto expectTurnedBack = [&](const Rect& asRead, const Rect& asOwn, const char* what) {
      std::pair<double, double> centre{asRead.x + (asRead.width / 2.0), asRead.y + (asRead.height / 2.0)};
      double width = read.Size().width;
      double height = read.Size().height;
      for (unsigned i = 0; i < unsigned{std::to_underlying(turn)}; ++i) {
        centre = CentreTurnedAnticlockwise(centre, width);
        std::swap(width, height);
      }
      EXPECT_DOUBLE_EQ(centre.first, asOwn.x + (asOwn.width / 2.0)) << what << " " << int{std::to_underlying(turn)};
      EXPECT_DOUBLE_EQ(centre.second, asOwn.y + (asOwn.height / 2.0)) << what << " " << int{std::to_underlying(turn)};
      EXPECT_DOUBLE_EQ(width, own.Size().width);
      EXPECT_DOUBLE_EQ(height, own.Size().height);
    };
    expectTurnedBack(read.Panel(), own.Panel(), "the panel");
    ASSERT_EQ(read.Places().size(), own.Places().size());
    for (std::size_t i = 0; i < read.Places().size(); ++i) {
      EXPECT_EQ(read.Places()[i].button, own.Places()[i].button);
      expectTurnedBack(read.Places()[i].rect, own.Places()[i].rect, read.Places()[i].label);
    }
  }
}

TEST(DeviceLayout, GivesThePanelThePanelViewsSize) {
  for (const DeviceProfile& device : EveryDevice()) {
    for (const ViewTurn turn : {ViewTurn::kAsRead, ViewTurn::kAsPanel}) {
      const DeviceLayout layout(device, turn);
      const PanelView view(device.panel, device.turn, turn);
      EXPECT_EQ(layout.Panel().width, view.Size().width) << device.name;
      EXPECT_EQ(layout.Panel().height, view.Size().height) << device.name;
    }
  }
}

TEST(DeviceLayout, KeepsEveryButtonInsideSeparateAndLargeEnoughForItsLabel) {
  for (const DeviceProfile& device : EveryDevice()) {
    for (const ViewTurn turn : {ViewTurn::kAsRead, ViewTurn::kAsPanel}) {
      const DeviceLayout layout(device, turn);
      ASSERT_EQ(layout.Places().size(), device.buttons.size()) << device.name;
      const Rect panel = layout.Panel();
      EXPECT_GE(panel.x, 0) << device.name;
      EXPECT_GE(panel.y, 0) << device.name;
      EXPECT_LE(panel.x + panel.width, layout.Size().width) << device.name;
      EXPECT_LE(panel.y + panel.height, layout.Size().height) << device.name;
      for (const ButtonPlace& place : layout.Places()) {
        const Rect& rect = place.rect;
        EXPECT_GE(rect.x, 0) << device.name << " " << place.label;
        EXPECT_GE(rect.y, 0) << device.name << " " << place.label;
        EXPECT_LE(rect.x + rect.width, layout.Size().width) << device.name << " " << place.label;
        EXPECT_LE(rect.y + rect.height, layout.Size().height) << device.name << " " << place.label;
        EXPECT_FALSE(Overlap(rect, panel)) << device.name << " " << place.label;
        // The button has space for its label in letters of 8 by 8, and for a
        // small margin on each side.
        EXPECT_GE(rect.width, static_cast<int>(std::strlen(place.label) * 8) + 4) << device.name << " " << place.label;
        EXPECT_GE(rect.height, 8 + 4) << device.name << " " << place.label;
        for (const ButtonPlace& other : layout.Places()) {
          if (&other != &place) {
            EXPECT_FALSE(Overlap(rect, other.rect)) << device.name << " " << place.label << " and " << other.label;
          }
        }
      }
    }
  }
}

TEST(DeviceLayout, FindsEachButtonWhereItIsAndNoneElsewhere) {
  for (const DeviceProfile& device : EveryDevice()) {
    for (const ViewTurn turn : {ViewTurn::kAsRead, ViewTurn::kAsPanel}) {
      const DeviceLayout layout(device, turn);
      for (const ButtonPlace& place : layout.Places()) {
        const float x = static_cast<float>(place.rect.x) + (static_cast<float>(place.rect.width) / 2);
        const float y = static_cast<float>(place.rect.y) + (static_cast<float>(place.rect.height) / 2);
        EXPECT_EQ(layout.ButtonAt(x, y), std::optional<Button>(place.button)) << device.name << " " << place.label;
        // A button includes its first column and row, but not the column and
        // row after its last.
        EXPECT_EQ(layout.ButtonAt(static_cast<float>(place.rect.x), y), std::optional<Button>(place.button));
        EXPECT_NE(layout.ButtonAt(static_cast<float>(place.rect.x + place.rect.width), y),
                  std::optional<Button>(place.button));
      }
      const Rect panel = layout.Panel();
      EXPECT_EQ(layout.ButtonAt(static_cast<float>(panel.x + 10), static_cast<float>(panel.y + 10)), std::nullopt);
      EXPECT_EQ(layout.ButtonAt(0.0F, 0.0F), std::nullopt);
    }
  }
}

// Returns `place`. If it is empty, records a failure and returns a place off
// the page, so that later checks of the place fail too.
PagePlace Placed(const std::optional<PagePlace>& place, const char* what) {
  if (!place) {
    ADD_FAILURE() << what << ": the point is not on the page";
    return PagePlace{.across = UINT16_MAX, .down = UINT16_MAX};
  }
  return *place;
}

TEST(DeviceLayout, MapsAPointOnThePanelToThePageAsRead) {
  const DeviceLayout layout(bn::hw::T5(), ViewTurn::kAsRead);
  const Rect panel = layout.Panel();
  // In the reading orientation, the T5's page is 540 wide and 960 high.
  EXPECT_EQ((std::array{panel.width, panel.height}), (std::array{540, 960}));
  const PagePlace place =
      Placed(layout.PlaceAt(static_cast<float>(panel.x) + 135.0F, static_cast<float>(panel.y) + 720.0F), "t5");
  EXPECT_EQ(place.across, 250);
  EXPECT_EQ(place.down, 750);
  // A point outside the panel has no place on the page, even on a button.
  EXPECT_EQ(layout.PlaceAt(static_cast<float>(panel.x) - 1.0F, static_cast<float>(panel.y)), std::nullopt);
  const Rect& left = PlaceOf(layout, Button::kLeft);
  EXPECT_EQ(layout.PlaceAt(static_cast<float>(left.x) + 1.0F, static_cast<float>(left.y) + 1.0F), std::nullopt);
}

TEST(DeviceLayout, MapsAPointOnThePanelInItsOwnOrientationToThePageAsRead) {
  // The reader turns these panels a quarter-turn clockwise, so a panel's first
  // pixel is at the top right of the page, and its last is at the bottom left.
  for (const DeviceProfile* device :
       {&bn::hw::X4(), &bn::hw::T5(), &bn::hw::A4(), &bn::hw::A4Lite(), &bn::hw::Metalio4()}) {
    const DeviceLayout layout(*device, ViewTurn::kAsPanel);
    const Rect panel = layout.Panel();
    const auto x = static_cast<float>(panel.x);
    const auto y = static_cast<float>(panel.y);
    const auto width = static_cast<float>(panel.width);
    const auto height = static_cast<float>(panel.height);
    const PagePlace first = Placed(layout.PlaceAt(x, y), device->name);
    EXPECT_EQ(first.across, 1000) << device->name;
    EXPECT_EQ(first.down, 0) << device->name;
    const PagePlace last = Placed(layout.PlaceAt(x + width - 0.001F, y + height - 0.001F), device->name);
    EXPECT_LE(last.across, 1) << device->name;
    EXPECT_GE(last.down, 999) << device->name;
    // A quarter of the way along the panel's first row is a quarter of the way
    // down the page.
    const PagePlace along = Placed(layout.PlaceAt(x + (width / 4.0F), y), device->name);
    EXPECT_EQ(along.across, 1000) << device->name;
    EXPECT_EQ(along.down, 250) << device->name;
  }
}

TEST(DeviceLayout, MapsAPointToTheSamePlaceOnThePageWhicheverWayTheLayoutIsTurned) {
  for (const DeviceProfile& device : EveryDevice()) {
    const DeviceLayout read(device, ViewTurn::kAsRead);
    const DeviceLayout turned(device, ViewTurn::kAsPanel);
    const Rect panel = read.Panel();
    const PagePlace place =
        Placed(read.PlaceAt(static_cast<float>(panel.x) + (0.3F * static_cast<float>(panel.width)),
                            static_cast<float>(panel.y) + (0.6F * static_cast<float>(panel.height))),
               device.name);
    EXPECT_EQ(place.across, 300) << device.name;
    EXPECT_EQ(place.down, 600) << device.name;
    // Turn the place as the layout was turned. A quarter-turn clockwise maps
    // `across` to `down`, and `down` to `across`, measured from the right.
    const unsigned turns = (4 - unsigned{std::to_underlying(device.turn)}) % 4;
    float across = 0.3F;
    float down = 0.6F;
    for (unsigned i = 0; i < turns; ++i) {
      const float before = down;
      down = across;
      across = 1.0F - before;
    }
    const Rect other = turned.Panel();
    const PagePlace again =
        Placed(turned.PlaceAt(static_cast<float>(other.x) + (across * static_cast<float>(other.width)),
                              static_cast<float>(other.y) + (down * static_cast<float>(other.height))),
               device.name);
    EXPECT_NEAR(again.across, 300, 1) << device.name;
    EXPECT_NEAR(again.down, 600, 1) << device.name;
  }
}

}  // namespace
