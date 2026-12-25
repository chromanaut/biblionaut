#include "reader/device_menu.h"

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "core/light.h"
#include "core/trace_stream.h"
#include "haptics_fakes.h"
#include "light_fakes.h"
#include "reader/actions.h"
#include "reader/control_session.h"
#include "reader/device_settings.h"
#include "reader/log_line.h"
#include "reader/menu.h"
#include "reader/menu_session.h"
#include "reader/reader_settings.h"
#include "stream_fakes.h"
#include "trace_fakes.h"

namespace {

using bn::core::LightAt;
using bn::reader::Action;
using bn::reader::ControlSession;
using bn::reader::DeviceMenu;
using bn::reader::MenuAfter;
using bn::reader::MenuItem;
using bn::reader::MenuSession;
using bn::reader::SleepScreen;

// A screen with a list of the device's settings and nothing else, which is not
// the book viewer's menu.
class SettingsScreen final : public bn::reader::MenuSource {
 public:
  std::string MenuTitle(std::uint16_t list) const override {
    return list == DeviceMenu::kSettings ? "Settings" : settings.Title(list);
  }
  std::size_t MenuCount(std::uint16_t list) const override { return settings.Count(list); }
  MenuItem MenuItemAt(std::uint16_t list, std::size_t index) const override { return settings.ItemAt(list, index); }
  bn::reader::MenuText MenuTextAt(std::uint16_t list, std::size_t index) const override {
    return settings.TextAt(list, index);
  }
  MenuAfter MenuChoose(std::uint16_t list, std::size_t index) override { return settings.Choose(list, index); }

  void Open() {
    static_cast<void>(settings.SyncLight());
    session.TheMenu().Open(DeviceMenu::kSettings);
  }
  // Acts on `action` as a screen does: on the page of controls where one is
  // open, and otherwise on the list.
  void Press(Action action) {
    if (!controls.IsOpen()) {
      static_cast<void>(session.Take({.action = action}));
      return;
    }
    const bool lightOpen = settings.LightOpen();
    const ControlSession::Done done = controls.Take({.action = action});
    if (lightOpen) {
      settings.SetLight(done);
    }
  }
  // The rows of `list`, each its label and, after slashes, its second line and
  // its value where it has them.
  std::vector<std::string> Rows(std::uint16_t list = DeviceMenu::kSettings) const {
    std::vector<std::string> rows;
    for (std::size_t index = 0; index < settings.Count(list); ++index) {
      const bn::reader::MenuText text = settings.TextAt(list, index);
      std::string row = text.label;
      EXPECT_EQ(text.second.empty(), !settings.ItemAt(list, index).second) << row;
      for (const std::string& more : {text.second, text.value}) {
        row += more.empty() ? "" : " / " + more;
      }
      rows.push_back(row);
    }
    return rows;
  }
  std::vector<std::string> Lines() const {
    std::vector<std::string> lines;
    for (const bn::test::StreamItem& item : bn::test::ParseStream(sink.received)) {
      if (item.isFrame && item.type == bn::core::FrameType::kText) {
        lines.push_back(item.Text());
      }
    }
    return lines;
  }
  bn::reader::ReaderSettings Kept() const {
    bn::reader::ReaderSettings result;
    device.Collect(result);
    return result;
  }

  bn::test::TraceFixture<64> trace;
  bn::test::FakeSink sink;
  bn::core::TraceStream stream{trace.tracer, sink};
  bn::test::FakeLight light;
  bn::test::FakeHaptics haptics;
  bn::reader::DeviceSettings device{stream};
  MenuSession session{*this};
  ControlSession controls{session};
  DeviceMenu settings{device, controls, stream};
};

TEST(DeviceMenu, HasARowForEachSettingThatTheDeviceHas) {
  SettingsScreen screen;
  EXPECT_EQ(screen.Rows(), std::vector<std::string>{"Sleep screen / The book's cover / \xE2\x80\xBA"});
  screen.device.UseHaptics(&screen.haptics);
  EXPECT_EQ(screen.Rows(), (std::vector<std::string>{"Sleep screen / The book's cover / \xE2\x80\xBA",
                                                     "Vibration / On / \xE2\x80\xBA"}));
  screen.light.level = LightAt(40);
  screen.device.UseLight(&screen.light);
  EXPECT_TRUE(screen.settings.SyncLight());
  EXPECT_EQ(screen.Rows(),
            (std::vector<std::string>{"Sleep screen / The book's cover / \xE2\x80\xBA", "Light / 40 / \xE2\x80\xBA",
                                      "Turn light off", "Vibration / On / \xE2\x80\xBA"}));
  screen.device.UseHaptics(nullptr);
  EXPECT_EQ(screen.Rows().back(), "Turn light off");
  EXPECT_EQ(screen.settings.Count(DeviceMenu::kSettings), 3U);
}

TEST(DeviceMenu, NumbersItsListsApartFromThoseOfAScreen) {
  SettingsScreen screen;
  screen.device.UseHaptics(&screen.haptics);
  EXPECT_FALSE(DeviceMenu::Has(0));
  EXPECT_FALSE(DeviceMenu::Has(0xFF));
  EXPECT_TRUE(DeviceMenu::Has(DeviceMenu::kSettings));
  for (std::size_t index = 0; index < screen.settings.Count(DeviceMenu::kSettings); ++index) {
    const MenuItem item = screen.settings.ItemAt(DeviceMenu::kSettings, index);
    ASSERT_EQ(item.kind, MenuItem::Kind::kList);
    EXPECT_TRUE(DeviceMenu::Has(item.list));
    EXPECT_NE(item.list, DeviceMenu::kSettings);
    // A list's title is the label of the row that opens it.
    EXPECT_EQ(screen.settings.Title(item.list), screen.settings.TextAt(DeviceMenu::kSettings, index).label);
  }
  EXPECT_EQ(screen.settings.Count(DeviceMenu::kVibration + 1), 0U);
}

TEST(DeviceMenu, SetsTheSleepScreenAndTheVibrationFromAnyScreensMenu) {
  SettingsScreen screen;
  screen.device.UseHaptics(&screen.haptics);
  screen.Open();
  screen.Press(Action::kSelect);
  EXPECT_EQ(screen.session.TheMenu().List(), DeviceMenu::kSleepScreens);
  EXPECT_EQ(screen.Rows(DeviceMenu::kSleepScreens),
            (std::vector<std::string>{"The book's cover", "A band over the page", "A plain page"}));
  // The list opens on the choice in force.
  EXPECT_EQ(screen.session.TheMenu().Mark(), 0U);
  screen.Press(Action::kNext);
  screen.Press(Action::kNext);
  screen.Press(Action::kSelect);
  EXPECT_EQ(screen.Kept().sleepScreen, SleepScreen::kPlain);
  EXPECT_TRUE(screen.device.Chosen());
  EXPECT_EQ(screen.session.TheMenu().List(), DeviceMenu::kSettings);
  EXPECT_EQ(screen.settings.TextAt(DeviceMenu::kSettings, 0).second, "A plain page");
  screen.Press(Action::kSelect);
  EXPECT_EQ(screen.session.TheMenu().Mark(), 2U);
  screen.Press(Action::kBack);

  screen.Press(Action::kNext);
  screen.Press(Action::kSelect);
  EXPECT_EQ(screen.session.TheMenu().List(), DeviceMenu::kVibration);
  EXPECT_EQ(screen.session.TheMenu().Mark(), 0U);
  screen.Press(Action::kNext);
  screen.Press(Action::kSelect);
  EXPECT_EQ(screen.haptics.sets, std::vector<bool>{false});
  EXPECT_EQ(screen.Kept().vibration, false);
  screen.Press(Action::kSelect);
  EXPECT_EQ(screen.session.TheMenu().Mark(), 1U);
}

TEST(DeviceMenu, SetsTheLightFromAnyScreensPageOfControls) {
  SettingsScreen screen;
  screen.light.level = LightAt(50);
  screen.light.warm = true;
  screen.light.warmth = 30;
  screen.device.UseLight(&screen.light);
  screen.session.UseButtonRow(true);
  screen.Open();
  screen.Press(Action::kNext);
  screen.Press(Action::kSelect);
  ASSERT_TRUE(screen.settings.LightOpen());
  EXPECT_TRUE(screen.session.TheMenu().IsOpen()) << "the list is still there under the page";
  ASSERT_EQ(screen.controls.Controls().size(), 2U);
  EXPECT_EQ(screen.settings.LightText(0).label + " " + screen.settings.LightText(0).value, "Brightness 50");
  EXPECT_EQ(screen.settings.LightText(1).label + " " + screen.settings.LightText(1).value, "Warmth 30");

  screen.Press(Action::kNextChapter);
  EXPECT_EQ(screen.light.level, LightAt(55));
  screen.Press(Action::kNext);
  screen.Press(Action::kPreviousChapter);
  EXPECT_EQ(screen.light.warmth, 25);
  EXPECT_EQ(screen.Kept().light, 55);
  EXPECT_EQ(screen.Kept().warmth, 25);
  bn::reader::LogLine line;
  screen.settings.AddLight(line);
  EXPECT_EQ(line.View(), "Light, at 55, warmth 25");
  EXPECT_EQ(screen.Lines(),
            (std::vector<std::string>{"book: light set to 55 by a button", "book: warmth set to 25 by a button"}));
  screen.Press(Action::kBack);
  EXPECT_FALSE(screen.settings.LightOpen());
  EXPECT_EQ(screen.settings.TextAt(DeviceMenu::kSettings, 1).second, "55");

  // A light of one color has no Warmth.
  screen.light.warm = false;
  screen.Press(Action::kSelect);
  ASSERT_TRUE(screen.settings.LightOpen());
  EXPECT_EQ(screen.controls.Controls().size(), 1U);
  EXPECT_EQ(screen.settings.WarmthAt(), 0);
}

TEST(DeviceMenu, ShowsAnAdjustmentAtOnceAndKeepsItOnceTheReaderHasLeftIt) {
  SettingsScreen screen;
  screen.light.level = LightAt(50);
  screen.light.warm = true;
  screen.device.UseLight(&screen.light);
  screen.Open();
  EXPECT_EQ(screen.settings.Choose(DeviceMenu::kSettings, 1), MenuAfter::kStay);
  ASSERT_TRUE(screen.settings.LightOpen());
  using Result = bn::reader::ControlPage::Result;
  screen.controls.Controls()[0].value = 70;
  screen.settings.SetLight({.result = Result::kChanged, .row = 0, .byFinger = true});
  EXPECT_EQ(screen.light.level, LightAt(70));
  EXPECT_FALSE(screen.Kept().light.has_value());
  screen.settings.SetLight({.row = 0, .byFinger = true, .settled = true});
  EXPECT_EQ(screen.Kept().light, 70);
  EXPECT_EQ(screen.light.sets.size(), 1U) << "a lift sets nothing more";
  screen.controls.Controls()[1].value = 80;
  screen.settings.SetLight({.result = Result::kChanged, .row = 1, .byFinger = true});
  EXPECT_EQ(screen.light.warmth, 80);
  EXPECT_FALSE(screen.Kept().warmth.has_value());
  screen.settings.SetLight({.result = Result::kMarked, .row = 1});
  EXPECT_FALSE(screen.Kept().warmth.has_value());
  screen.settings.SetLight({.row = 1, .byFinger = true, .settled = true});
  EXPECT_EQ(screen.Kept().warmth, 80);
  EXPECT_EQ(screen.Lines(),
            (std::vector<std::string>{"book: light set to 70 by a finger", "book: warmth set to 80 by a finger"}));
}

TEST(DeviceMenu, FollowsAKeyThatSwitchesTheLightInItsRowsAndOnItsPage) {
  SettingsScreen screen;
  screen.light.level = LightAt(50);
  screen.device.UseLight(&screen.light);
  screen.Open();
  EXPECT_FALSE(screen.settings.SyncLight());
  static_cast<void>(screen.light.Toggle());
  EXPECT_TRUE(screen.settings.SyncLight());
  EXPECT_FALSE(screen.settings.SyncLight());
  EXPECT_EQ(screen.Rows()[1], "Light / 0 / \xE2\x80\xBA");
  EXPECT_EQ(screen.Rows()[2], "Turn light on");

  // Its row switches it too, and closes the menu.
  EXPECT_EQ(screen.settings.Choose(DeviceMenu::kSettings, 2), MenuAfter::kClose);
  EXPECT_EQ(screen.light.level, LightAt(50));
  EXPECT_TRUE(screen.settings.SyncLight());

  ASSERT_EQ(screen.settings.Choose(DeviceMenu::kSettings, 1), MenuAfter::kStay);
  EXPECT_EQ(screen.settings.LightAt(), 50);
  static_cast<void>(screen.light.Toggle());
  EXPECT_TRUE(screen.settings.SyncLight());
  EXPECT_EQ(screen.settings.LightAt(), 0);
  screen.Press(Action::kBack);
  // The page opens where the light is, even before the rows have followed it.
  static_cast<void>(screen.light.Toggle());
  ASSERT_EQ(screen.settings.Choose(DeviceMenu::kSettings, 1), MenuAfter::kStay);
  EXPECT_EQ(screen.settings.LightAt(), 50);
  EXPECT_FALSE(screen.settings.SyncLight());
  static_cast<void>(screen.light.Toggle());
  EXPECT_TRUE(screen.settings.SyncLight());
  // What the page itself sets is not news to it.
  screen.Press(Action::kNextChapter);
  EXPECT_EQ(screen.light.level, LightAt(5));
  EXPECT_FALSE(screen.settings.SyncLight());
}

}  // namespace
