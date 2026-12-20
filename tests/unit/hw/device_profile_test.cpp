#include "desktop/device_profile.h"

#include <gtest/gtest.h>

#include <cstddef>
#include <cstring>
#include <set>
#include <utility>

namespace {

using bn::hw::ButtonSpot;
using bn::hw::DeviceProfile;
using bn::hw::Devices;
using bn::hw::Edge;
using bn::hw::FindDevice;
using bn::hw::ReadingTurn;
using bn::hw::T5;
using bn::hw::X4;

TEST(DeviceProfile, FindsEachDeviceByItsName) {
  ASSERT_FALSE(Devices().empty());
  EXPECT_EQ(&Devices()[0], &X4());
  for (const DeviceProfile& device : Devices()) {
    EXPECT_EQ(FindDevice(device.name), &device) << device.name;
  }
  EXPECT_EQ(FindDevice("x4"), &X4());
  EXPECT_EQ(FindDevice("t5"), &T5());
  EXPECT_EQ(FindDevice("a4"), &bn::hw::A4());
  EXPECT_EQ(FindDevice("a4lite"), &bn::hw::A4Lite());
  EXPECT_EQ(FindDevice("X4"), nullptr);
  EXPECT_EQ(FindDevice(""), nullptr);
  EXPECT_EQ(FindDevice("x9"), nullptr);
}

TEST(DeviceProfile, PlacesEachDevicesButtonsWithinItsEdgesAndApart) {
  for (const DeviceProfile& device : Devices()) {
    EXPECT_GT(device.panel.width, 0) << device.name;
    EXPECT_GT(device.panel.height, 0) << device.name;
    EXPECT_GT(device.times.fullRefreshUs, 0u) << device.name;
    EXPECT_GT(device.times.halfRefreshUs, 0u) << device.name;
    EXPECT_GT(device.times.fastRefreshUs, 0u) << device.name;
    ASSERT_LE(device.buttons.size(), bn::hw::kMaxButtonSpots) << device.name;

    // When the device is held for reading, the panel is this wide and high.
    const bool sideways = unsigned{std::to_underlying(device.turn)} % 2 == 1;
    const int across = sideways ? device.panel.height : device.panel.width;
    const int down = sideways ? device.panel.width : device.panel.height;
    for (std::size_t i = 0; i < device.buttons.size(); ++i) {
      const ButtonSpot& spot = device.buttons[i];
      const int edgeLength = spot.edge == Edge::kTop || spot.edge == Edge::kBottom ? across : down;
      EXPECT_GE(spot.start, 0) << spot.label;
      EXPECT_LE(spot.start + spot.length, edgeLength) << spot.label;
      // Long enough along its edge, and the strip deep enough across it,
      // for its label in 8 by 8 letters.
      EXPECT_GE(spot.length, static_cast<int>(std::strlen(spot.label) * 8) + 4) << spot.label;
      EXPECT_LE(std::strlen(spot.label), 7u) << spot.label;
      // No two spots on an edge overlap, whatever buttons they are.
      for (std::size_t j = i + 1; j < device.buttons.size(); ++j) {
        const ButtonSpot& other = device.buttons[j];
        if (other.edge == spot.edge) {
          EXPECT_TRUE(spot.start + spot.length <= other.start || other.start + other.length <= spot.start)
              << spot.label << " and " << other.label;
        }
      }
    }
  }
}

TEST(DeviceProfile, DescribesTheX4AsItWasMeasured) {
  const DeviceProfile& x4 = X4();
  EXPECT_STREQ(x4.name, "x4");
  EXPECT_EQ(x4.panel.width, 800);
  EXPECT_EQ(x4.panel.height, 480);
  EXPECT_EQ(x4.turn, ReadingTurn::kClockwise);
  EXPECT_EQ(x4.times.fullRefreshUs, 3'579'000u);
  EXPECT_EQ(x4.times.halfRefreshUs, 1'571'000u);
  EXPECT_EQ(x4.times.fastRefreshUs, 418'000u);
  EXPECT_EQ(x4.times.powerOffUs, 139'000u);
  // Its seven buttons, each at one spot.
  std::set<bn::core::Button> buttons;
  for (const ButtonSpot& spot : x4.buttons) {
    EXPECT_TRUE(buttons.insert(spot.button).second) << spot.label;
  }
  EXPECT_EQ(buttons.size(), bn::core::kButtonCount);
}

TEST(DeviceProfile, DescribesTheT5WithTheWaitForEachRefresh) {
  const DeviceProfile& t5 = T5();
  EXPECT_STREQ(t5.name, "t5");
  EXPECT_EQ(t5.panel.width, 960);
  EXPECT_EQ(t5.panel.height, 540);
  EXPECT_EQ(t5.turn, ReadingTurn::kClockwise);
  EXPECT_EQ(t5.levels, 4u);
  EXPECT_EQ(t5.kind, bn::hw::PanelKind::kLevels);
  EXPECT_EQ(t5.times.fullRefreshUs, 942'000u);
  EXPECT_EQ(t5.times.halfRefreshUs, 567'000u);
  EXPECT_EQ(t5.times.fastRefreshUs, 310'000u);
  // No gray pass: the grays are part of the single refresh. And every refresh
  // powers the voltages down itself.
  EXPECT_EQ(t5.times.grayRefreshUs, 0u);
  EXPECT_EQ(t5.times.powerOffUs, 0u);
  // BOOT and the user key; touch stands in for the other buttons.
  std::set<bn::core::Button> buttons;
  for (const ButtonSpot& spot : t5.buttons) {
    buttons.insert(spot.button);
  }
  EXPECT_EQ(buttons, (std::set<bn::core::Button>{bn::core::Button::kLeft, bn::core::Button::kRight}));
  // Both on the left edge, in its lower half, BOOT (Right) above the key.
  ASSERT_EQ(t5.buttons.size(), 2u);
  const ButtonSpot& boot = t5.buttons[0];
  const ButtonSpot& key = t5.buttons[1];
  EXPECT_EQ(boot.button, bn::core::Button::kRight);
  EXPECT_EQ(key.button, bn::core::Button::kLeft);
  for (const ButtonSpot& spot : t5.buttons) {
    EXPECT_EQ(spot.edge, Edge::kLeft) << spot.label;
    EXPECT_GE(spot.start, t5.panel.width / 2) << spot.label;
  }
  EXPECT_LT(boot.start + boot.length, key.start);
  EXPECT_TRUE(t5.touch);
  EXPECT_EQ(t5.heapPsramBytes, 8388608u);
  // The whole of the fonts partition, 14 MB, mapped at once.
  EXPECT_GE(t5.fontPages * bn::hw::kFontPageBytes, 14680064u);
}

TEST(DeviceProfile, DescribesTheEegoreadButtonsAndMemory) {
  for (const DeviceProfile* device : {&bn::hw::A4(), &bn::hw::A4Lite()}) {
    SCOPED_TRACE(device->name);
    ASSERT_EQ(device->buttons.size(), 3u);
    EXPECT_EQ(device->buttons[0].button, bn::core::Button::kUp);
    EXPECT_EQ(device->buttons[1].button, bn::core::Button::kDown);
    EXPECT_EQ(device->buttons[2].button, bn::core::Button::kPower);
    EXPECT_EQ(device->buttons[0].edge, Edge::kRight);
    EXPECT_EQ(device->buttons[1].edge, Edge::kRight);
    EXPECT_LT(device->buttons[0].start, device->buttons[1].start);
    EXPECT_EQ(device->buttons[2].edge, Edge::kTop);
    EXPECT_FALSE(device->buttonRow);
    EXPECT_EQ(device->heapPsramBytes, 8388608u);
    EXPECT_EQ(device->fontPages, 370u);
  }
}

TEST(DeviceProfile, DescribesTouchAndPanelKindIndependently) {
  for (const DeviceProfile& device : Devices()) {
    EXPECT_EQ(device.touch, &device == &T5() || &device == &bn::hw::A4() || &device == &bn::hw::A4Lite())
        << device.name;
    EXPECT_EQ(device.kind == bn::hw::PanelKind::kLevels, &device == &T5()) << device.name;
  }
}

}  // namespace
