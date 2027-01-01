#include "desktop/device_profile.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstring>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "core/power.h"
#include "device_traits.h"
#include "devices.h"
#include "hw/platform.h"
#include "hw/refresh_trials.h"

namespace {

using bn::hw::ButtonSpot;
using bn::hw::DeviceProfile;
using bn::hw::Devices;
using bn::hw::Edge;
using bn::hw::FindDevice;
using bn::hw::ReadingTurn;
using bn::hw::T5;
using bn::hw::X4;

TEST(DeviceProfile, DescribesHowToRequestSleepSeparatelyFromHowToWake) {
  EXPECT_EQ(T5().config.traits.power.key, bn::core::PowerKey::kWakeOnly);
  EXPECT_EQ(T5().config.traits.power.wake, bn::core::WakeGesture::kHold);
  EXPECT_EQ(bn::hw::kPaperS3Config.traits.power.key, bn::core::PowerKey::kWakeOnly);
  EXPECT_EQ(bn::hw::kPaperS3Config.traits.power.wake, bn::core::WakeGesture::kPress);
  EXPECT_EQ(X4().config.traits.power.key, bn::core::PowerKey::kReadable);
  EXPECT_EQ(X4().config.traits.power.wake, bn::core::WakeGesture::kHold);
}

TEST(DeviceProfile, SuppliesTheDensityOfEachPanel) {
  EXPECT_EQ(X4().config.traits.pixelsPerInch, 217);
  EXPECT_EQ(bn::hw::X3().config.traits.pixelsPerInch, 257);
  EXPECT_EQ(T5().config.traits.pixelsPerInch, 234);
  EXPECT_EQ(bn::hw::kPaperS3Config.traits.pixelsPerInch, 234);
  EXPECT_EQ(bn::hw::kMetalio4PlusConfig.traits.pixelsPerInch, 297);
  EXPECT_EQ(bn::hw::Metalio4().config.traits.pixelsPerInch, 235);
  EXPECT_EQ(bn::hw::A4().config.traits.pixelsPerInch, 238);
  EXPECT_EQ(bn::hw::A4Lite().config.traits.pixelsPerInch, 238);
}

TEST(DeviceProfile, PortsExposeTheSelectedConfiguration) {
  const auto& config = bn::hw::ChosenDevice().config;
  const auto controls = bn::hw::SystemPower().Controls();
  EXPECT_EQ(controls.key, config.traits.power.key);
  EXPECT_EQ(controls.wake, config.traits.power.wake);
  EXPECT_EQ(bn::hw::PanelDensity(), config.traits.pixelsPerInch);
  EXPECT_EQ(bn::hw::HasButtonRow(), config.traits.buttonRow);
  EXPECT_STREQ(bn::hw::DeviceName(), config.name);
  EXPECT_STREQ(bn::hw::SystemRefreshTrials().profile, config.trials.profile);
}

TEST(DeviceProfile, ExposesOnlyTheTrialsValidatedOnEachPort) {
  for (const auto& device : Devices()) {
    EXPECT_STREQ(device.config.trials.profile, device.name);
    EXPECT_EQ(device.config.trials.pressure, &device == &X4() || &device == &bn::hw::X3());
  }
  EXPECT_STREQ(bn::hw::kPaperS3Config.trials.profile, "papers3");
  EXPECT_FALSE(bn::hw::kPaperS3Config.trials.pressure);
  EXPECT_STREQ(bn::hw::kMetalio4PlusConfig.trials.profile, "metalio4plus");
  EXPECT_FALSE(bn::hw::kMetalio4PlusConfig.trials.pressure);
  EXPECT_FALSE(bn::hw::kMetalio4PlusConfig.trials.sleep);
  EXPECT_FALSE(bn::hw::kMetalio4PlusConfig.trials.policy);
  EXPECT_TRUE(bn::hw::kT5Config.trials.sleep);
  EXPECT_EQ(bn::hw::kUnknownConfig.trials.profile, nullptr);
}

TEST(DeviceProfile, NamesTheMakerAndTheModelOfEachDevice) {
  std::vector<std::string> names;
  for (const auto& device : Devices()) {
    names.emplace_back(device.config.name);
  }
  names.emplace_back(bn::hw::kPaperS3Config.name);
  names.emplace_back(bn::hw::kMetalio4PlusConfig.name);
  std::ranges::sort(names);
  // The About list fits 38 characters on a line.
  EXPECT_EQ(names,
            (std::vector<std::string>{"Eegoread A4", "Eegoread A4 Lite", "LilyGo T5 S3 Pro Lite", "M5Stack PaperS3",
                                      "Metalio E-Ink 4", "Metalio E-Ink 4 Plus", "Xteink X3", "Xteink X4"}));
  EXPECT_STREQ(bn::hw::kUnknownConfig.name, "");
}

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
  EXPECT_EQ(FindDevice("metalio4"), &bn::hw::Metalio4());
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

TEST(DeviceProfile, GivesEveryPanelGhostsThatStayWithinTheirBounds) {
  for (const DeviceProfile& device : bn::hw::Devices()) {
    EXPECT_GT(device.ghosts.first, 0) << device.name;
    EXPECT_LE(device.ghosts.first, device.ghosts.limit) << device.name;
    EXPECT_LT(device.ghosts.limit, bn::hw::kGhostWhole) << device.name;
    EXPECT_LT(device.ghosts.fade, bn::hw::kGhostWhole) << device.name;
    EXPECT_LT(device.ghosts.grayAfterBlack, bn::hw::kGhostWhole) << device.name;
    // Only a panel with a gray pass draws a gray in two steps.
    EXPECT_EQ(device.ghosts.grayAfterBlack != 0, device.times.grayRefreshUs != 0) << device.name;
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
  EXPECT_EQ(t5.config.traits.kind, bn::hw::PanelKind::kLevels);
  EXPECT_EQ(t5.times.fullRefreshUs, 876'000u);
  EXPECT_EQ(t5.times.halfRefreshUs, 501'000u);
  EXPECT_EQ(t5.times.fastRefreshUs, 307'000u);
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

// The menus draw what a finger needs on each device without the row
// (ui::MenuDrawer::Frame::ForFinger()).
TEST(DeviceProfile, EachDeviceHasEitherARowOfButtonsOrATouchScreen) {
  for (const DeviceProfile& device : bn::hw::Devices()) {
    EXPECT_NE(device.config.traits.buttonRow, device.touch) << device.name;
  }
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
    EXPECT_FALSE(device->config.traits.buttonRow);
    EXPECT_EQ(device->heapPsramBytes, 8388608u);
    EXPECT_EQ(device->fontPages, 370u);
  }
}

TEST(DeviceProfile, DescribesTheMetalioEInk4AsItWasMeasured) {
  const DeviceProfile& device = bn::hw::Metalio4();
  EXPECT_STREQ(device.name, "metalio4");
  // The X4's panel and controller: the same size, turn, grays and planes.
  EXPECT_EQ(device.panel.width, X4().panel.width);
  EXPECT_EQ(device.panel.height, X4().panel.height);
  EXPECT_EQ(device.turn, ReadingTurn::kClockwise);
  EXPECT_EQ(device.levels, 4u);
  EXPECT_EQ(device.config.traits.kind, bn::hw::PanelKind::kPlanes);
  EXPECT_EQ(device.planes, X4().planes);
  // What the device took with its voltages off at the start: 871 ms for a
  // full or a half refresh and 338 for a fast one. With the voltages already
  // on, a gray pass with the switch-off after it took 208.
  const bn::hw::PanelTimes& times = device.times;
  EXPECT_EQ(times.powerOnUs + times.fullRefreshUs, 871'000u);
  EXPECT_EQ(times.powerOnUs + times.halfRefreshUs, 871'000u);
  EXPECT_EQ(times.powerOnUs + times.fastRefreshUs, 338'000u);
  EXPECT_EQ(times.powerOnUs, 80'000u);
  EXPECT_EQ(times.grayRefreshUs + times.powerOffUs, 208'000u);
  EXPECT_EQ(times.powerOffUs, 138'000u);
  // The keys on the case first, then the keys drawn below the page from the
  // left: Home, Previous and Next, which are Back, Up and Down.
  ASSERT_EQ(device.buttons.size(), 6u);
  const auto onCase = device.buttons.first(3);
  EXPECT_EQ(onCase[0].button, bn::core::Button::kUp);
  EXPECT_EQ(onCase[1].button, bn::core::Button::kDown);
  EXPECT_EQ(onCase[2].button, bn::core::Button::kPower);
  EXPECT_LT(onCase[0].start, onCase[1].start);
  for (const ButtonSpot& spot : onCase) {
    EXPECT_NE(spot.edge, Edge::kBottom) << spot.label;
  }
  const auto drawn = device.buttons.last(3);
  EXPECT_EQ(drawn[0].button, bn::core::Button::kBack);
  EXPECT_EQ(drawn[1].button, bn::core::Button::kUp);
  EXPECT_EQ(drawn[2].button, bn::core::Button::kDown);
  // Each drawn key is centered where the touch panel reports it, across a
  // page of 480.
  constexpr std::array<int, 3> kCenters = {80, 240, 400};
  for (std::size_t i = 0; i < drawn.size(); ++i) {
    EXPECT_EQ(drawn[i].edge, Edge::kBottom) << drawn[i].label;
    EXPECT_EQ(drawn[i].start + (drawn[i].length / 2), kCenters[i]) << drawn[i].label;
  }
  EXPECT_FALSE(device.config.traits.buttonRow);
  EXPECT_TRUE(device.touch);
  EXPECT_FALSE(device.light);
  EXPECT_TRUE(device.haptics);
  EXPECT_EQ(device.heapPsramBytes, 8388608u);
  // The whole of the fonts partition, 14 MB, mapped at once.
  EXPECT_GE(device.fontPages * bn::hw::kFontPageBytes, 14680064u);
}

TEST(DeviceProfile, DescribesTouchPanelKindAndMotorIndependently) {
  for (const DeviceProfile& device : Devices()) {
    EXPECT_EQ(device.touch, &device == &T5() || &device == &bn::hw::A4() || &device == &bn::hw::A4Lite() ||
                                &device == &bn::hw::Metalio4())
        << device.name;
    EXPECT_EQ(device.config.traits.kind == bn::hw::PanelKind::kLevels, &device == &T5()) << device.name;
    EXPECT_EQ(device.light, &device == &T5() || &device == &bn::hw::A4()) << device.name;
    EXPECT_EQ(device.haptics, &device == &bn::hw::Metalio4()) << device.name;
  }
}

}  // namespace
