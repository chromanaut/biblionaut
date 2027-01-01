#include "settings/device_menu.h"

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <vector>

#include "core/date_time.h"
#include "core/light.h"
#include "core/log_line.h"
#include "core/trace_stream.h"
#include "core/wall_clock.h"
#include "haptics_fakes.h"
#include "light_fakes.h"
#include "settings/device_settings.h"
#include "settings/reader_settings.h"
#include "stream_fakes.h"
#include "trace_fakes.h"
#include "ui/actions.h"
#include "ui/control_session.h"
#include "ui/menu.h"
#include "ui/menu_session.h"

namespace {

using bn::core::LightAt;
using bn::reader::DeviceMenu;
using bn::reader::SleepScreen;
using bn::ui::Action;
using bn::ui::ControlSession;
using bn::ui::MenuAfter;
using bn::ui::MenuItem;
using bn::ui::MenuSession;

// A screen whose menu has only the list of the device's settings.
class SettingsScreen final : public bn::ui::MenuSource {
 public:
  std::string MenuTitle(std::uint16_t list) const override {
    return list == DeviceMenu::kSettings ? "Settings" : settings.Title(list);
  }
  std::size_t MenuCount(std::uint16_t list) const override { return settings.Count(list); }
  MenuItem MenuItemAt(std::uint16_t list, std::size_t index) const override { return settings.ItemAt(list, index); }
  bn::ui::MenuText MenuTextAt(std::uint16_t list, std::size_t index) const override {
    return settings.TextAt(list, index);
  }
  MenuAfter MenuChoose(std::uint16_t list, std::size_t index) override { return settings.Choose(list, index); }

  void Open() {
    static_cast<void>(settings.SyncLight());
    session.TheMenu().Open(DeviceMenu::kSettings);
  }
  // Passes `action` to the page of controls if it is open, and otherwise to the
  // list, as a screen does.
  void Press(Action action) {
    if (!controls.IsOpen()) {
      if (session.Take({.action = action}) == bn::ui::Menu::Result::kEntered) {
        settings.Entered(session.TheMenu().List());
      }
      return;
    }
    const bool lightOpen = settings.LightOpen();
    const ControlSession::Done done = controls.Take({.action = action});
    if (lightOpen) {
      settings.SetLight(done);
    }
  }
  // Presses next `times` times, and then select.
  void Select(std::size_t times) {
    for (std::size_t i = 0; i < times; ++i) {
      Press(Action::kNext);
    }
    Press(Action::kSelect);
  }
  // Return the title, the number of rows, and the text of a row of the list shown.
  std::string Title() const { return MenuTitle(session.TheMenu().List()); }
  std::size_t Shown() const { return MenuCount(session.TheMenu().List()); }
  bn::ui::MenuText Text(std::size_t index) const { return MenuTextAt(session.TheMenu().List(), index); }
  // Returns the rows of `list`, each as its label and, if it has them, its
  // second line and its value, with slashes between them.
  std::vector<std::string> Rows(std::uint16_t list = DeviceMenu::kSettings) const {
    std::vector<std::string> rows;
    for (std::size_t index = 0; index < settings.Count(list); ++index) {
      const bn::ui::MenuText text = settings.TextAt(list, index);
      std::string row = text.label;
      EXPECT_EQ(text.second.empty(), !settings.ItemAt(list, index).second) << row;
      for (const std::string& more : {text.second, text.value}) {
        row += more.empty() ? "" : " / " + more;
      }
      rows.push_back(row);
    }
    return rows;
  }
  // Returns the state of the switch in row `index` of kSettings, or no value if
  // the row has no switch.
  std::optional<bool> Switch(std::size_t index) const { return settings.TextAt(DeviceMenu::kSettings, index).switchOn; }
  std::vector<std::string> Lines() const { return bn::test::TextLines(sink.received); }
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
  EXPECT_EQ(screen.Rows(), std::vector<std::string>{"Sleep screen / The book's cover"});
  screen.device.UseHaptics(&screen.haptics);
  EXPECT_EQ(screen.Rows(), (std::vector<std::string>{"Sleep screen / The book's cover", "Vibration / On"}));
  screen.light.level = LightAt(40);
  screen.device.UseLight(&screen.light);
  EXPECT_TRUE(screen.settings.SyncLight());
  EXPECT_EQ(screen.Rows(),
            (std::vector<std::string>{"Sleep screen / The book's cover", "Light / 40", "Vibration / On"}));
  screen.device.UseHaptics(nullptr);
  EXPECT_EQ(screen.Rows().back(), "Light / 40");
  EXPECT_EQ(screen.settings.Count(DeviceMenu::kSettings), 2U);
}

TEST(DeviceMenu, HasSleepOnlyIfItIsOfferedAndRequestsItOnce) {
  SettingsScreen screen;
  screen.device.UseHaptics(&screen.haptics);
  EXPECT_FALSE(screen.settings.HasSleep());
  EXPECT_EQ(screen.settings.EndRows(), 0U);
  screen.device.OfferSleep(true);
  EXPECT_TRUE(screen.settings.HasSleep());
  EXPECT_EQ(screen.settings.EndRows(), 1U);
  EXPECT_EQ(screen.Rows(),
            (std::vector<std::string>{"Sleep screen / The book's cover", "Vibration / On", "Sleep / On battery only"}));
  EXPECT_FALSE(screen.device.TakeSleepRequest());
  EXPECT_EQ(screen.settings.Choose(DeviceMenu::kSettings, 2), MenuAfter::kClose);
  EXPECT_TRUE(screen.device.SleepRequested());
  EXPECT_TRUE(screen.device.TakeSleepRequest());
  EXPECT_FALSE(screen.device.TakeSleepRequest());
  EXPECT_FALSE(screen.device.Chosen()) << "there is nothing to save";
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
  // The mark begins on the current value.
  EXPECT_EQ(screen.session.TheMenu().Mark(), 0U);
  screen.Press(Action::kNext);
  screen.Press(Action::kNext);
  screen.Press(Action::kSelect);
  EXPECT_EQ(screen.Kept().sleepScreen, SleepScreen::kPlain);
  EXPECT_TRUE(screen.device.Chosen());
  EXPECT_EQ(screen.session.TheMenu().List(), DeviceMenu::kSettings);
  EXPECT_EQ(screen.settings.TextAt(DeviceMenu::kSettings, 0).value, "A plain page");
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
  bn::core::LogLine line;
  screen.settings.AddLight(line);
  EXPECT_EQ(line.View(), "Light, at 55, warmth 25");
  EXPECT_EQ(screen.Lines(),
            (std::vector<std::string>{"book: light set to 55 by a button", "book: warmth set to 25 by a button"}));
  screen.Press(Action::kBack);
  EXPECT_FALSE(screen.settings.LightOpen());
  EXPECT_EQ(screen.settings.TextAt(DeviceMenu::kSettings, 1).value, "55");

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
  using Result = bn::ui::ControlPage::Result;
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

TEST(DeviceMenu, TogglesTheLightWithTheSwitchInItsRowAndNothingInAnyOtherRow) {
  SettingsScreen screen;
  screen.light.level = LightAt(50);
  screen.device.UseLight(&screen.light);
  screen.device.UseHaptics(&screen.haptics);
  screen.Open();
  EXPECT_TRUE(screen.settings.Toggle(DeviceMenu::kSettings, 1));
  EXPECT_EQ(screen.light.level, 0);
  EXPECT_EQ(screen.Rows()[1], "Light");
  EXPECT_EQ(screen.Switch(1), false);
  EXPECT_FALSE(screen.settings.SyncLight()) << "Toggle() has already updated the rows";
  EXPECT_EQ(screen.Kept().lightOn, false);
  EXPECT_TRUE(screen.settings.Toggle(DeviceMenu::kSettings, 1));
  EXPECT_EQ(screen.light.level, LightAt(50));
  EXPECT_EQ(screen.Rows()[1], "Light / 50");
  EXPECT_EQ(screen.Switch(1), true);

  // Sleep screen, Vibration, and an index past the end have no switch.
  for (const std::size_t index : {0U, 2U, 3U}) {
    EXPECT_EQ(screen.Switch(index), std::nullopt) << index;
    EXPECT_FALSE(screen.settings.Toggle(DeviceMenu::kSettings, index)) << index;
  }
  EXPECT_FALSE(screen.settings.Toggle(DeviceMenu::kVibration, 1));
  EXPECT_EQ(screen.light.level, LightAt(50));
  EXPECT_TRUE(screen.device.Vibration());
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
  EXPECT_EQ(screen.Rows()[1], "Light");
  EXPECT_EQ(screen.Switch(1), false);
  static_cast<void>(screen.light.Toggle());
  EXPECT_TRUE(screen.settings.SyncLight());
  EXPECT_EQ(screen.Rows()[1], "Light / 50");
  EXPECT_EQ(screen.Switch(1), true);

  ASSERT_EQ(screen.settings.Choose(DeviceMenu::kSettings, 1), MenuAfter::kStay);
  EXPECT_EQ(screen.settings.LightAt(), 50);
  static_cast<void>(screen.light.Toggle());
  EXPECT_TRUE(screen.settings.SyncLight());
  EXPECT_EQ(screen.settings.LightAt(), 0);
  screen.Press(Action::kBack);
  // The page opens with the light's level, even before SyncLight().
  static_cast<void>(screen.light.Toggle());
  ASSERT_EQ(screen.settings.Choose(DeviceMenu::kSettings, 1), MenuAfter::kStay);
  EXPECT_EQ(screen.settings.LightAt(), 50);
  EXPECT_FALSE(screen.settings.SyncLight());
  static_cast<void>(screen.light.Toggle());
  EXPECT_TRUE(screen.settings.SyncLight());
  // SyncLight() does not report a change that the page itself made.
  screen.Press(Action::kNextChapter);
  EXPECT_EQ(screen.light.level, LightAt(5));
  EXPECT_FALSE(screen.settings.SyncLight());
}

class LocalClock final : public bn::core::WallClock {
 public:
  using Status = bn::core::WallClockStatus;
  bn::core::DateTime earliest{.year = 2026, .month = 12, .day = 31, .hour = 23, .minute = 59, .second = 42};
  std::expected<bn::core::DateTime, Status> now =
      bn::core::DateTime{.year = 2028, .month = 2, .day = 29, .hour = 23, .minute = 59, .second = 31};
  Status result = Status::kOk;
  int reads = 0;
  int writes = 0;

  bn::core::DateTime Earliest() noexcept override { return earliest; }
  std::expected<bn::core::DateTime, Status> Read() noexcept override {
    ++reads;
    return now;
  }
  Status Set(const bn::core::DateTime& time) noexcept override {
    ++writes;
    if (result == Status::kOk) {
      now = time;
    }
    return result;
  }
};

TEST(DeviceMenu, ReadsTheClockOnlyOnEntryAndDiscardsEditsOnBack) {
  SettingsScreen screen;
  LocalClock clock;
  screen.device.UseWallClock(&clock);
  screen.Open();
  EXPECT_EQ(screen.Rows(), (std::vector<std::string>{"Sleep screen / The book's cover", "Date and time"}));
  EXPECT_EQ(clock.reads, 0);
  screen.Select(1);
  EXPECT_EQ(screen.Title(), "Date and time");
  EXPECT_EQ(screen.Text(5).value, "2028-02-29 23:59");
  screen.Select(0);
  EXPECT_EQ(screen.session.TheMenu().Mark(), 1U);
  EXPECT_EQ(screen.Text(0).label, "2027");
  EXPECT_EQ(screen.Text(screen.Shown() - 1).label, "2099");
  screen.Select(1);  // 2029, no February 29.
  EXPECT_EQ(screen.Text(5).value, "2029-02-28 23:59");
  screen.Select(2);
  EXPECT_EQ(screen.Shown(), 28U);
  screen.Press(Action::kBack);
  screen.Press(Action::kBack);
  EXPECT_EQ(clock.reads, 1);
  EXPECT_EQ(clock.writes, 0);
  screen.Select(0);
  EXPECT_EQ(screen.Text(5).value, "2028-02-29 23:59");
  EXPECT_EQ(clock.reads, 2);
}

TEST(DeviceMenu, SetsAnUnsetClockOnlyOnConfirmationAndUsesTheFirstAllowedMinute) {
  SettingsScreen screen;
  LocalClock clock;
  clock.now = std::unexpected(LocalClock::Status::kNotSet);
  screen.device.UseWallClock(&clock);
  screen.Open();
  screen.Select(1);
  EXPECT_EQ(screen.Rows(screen.session.TheMenu().List()),
            (std::vector<std::string>{"Year / 2027", "Month / 01", "Day / 01", "Hour (24-hour) / 00", "Minute / 00",
                                      "Set clock / Not set"}));
  screen.Select(1);  // Month
  EXPECT_EQ(screen.Shown(), 12U);
  screen.Select(3);  // April
  screen.Select(1);  // Day
  EXPECT_EQ(screen.Shown(), 30U);
  screen.Press(Action::kPrevious);
  screen.Select(0);  // 30
  screen.Select(1);  // Hour
  EXPECT_EQ(screen.Shown(), 24U);
  screen.Select(14);
  screen.Select(1);  // Minute
  EXPECT_EQ(screen.Shown(), 60U);
  screen.Select(5);
  EXPECT_EQ(screen.Rows(screen.session.TheMenu().List()),
            (std::vector<std::string>{"Year / 2027", "Month / 04", "Day / 30", "Hour (24-hour) / 14", "Minute / 05",
                                      "Set clock / Not set"}));
  EXPECT_EQ(clock.writes, 0);
  screen.Select(1);
  EXPECT_EQ(clock.writes, 1);
  ASSERT_TRUE(clock.now);
  EXPECT_EQ(*clock.now, (bn::core::DateTime{.year = 2027, .month = 4, .day = 30, .hour = 14, .minute = 5}));
  EXPECT_EQ(screen.Title(), "Settings");
  EXPECT_EQ(screen.Text(1).value, "Clock set");
  EXPECT_FALSE(screen.device.Chosen());
}

TEST(DeviceMenu, RejectsEarlierTimesAndKeepsTheDraftForRetry) {
  SettingsScreen screen;
  LocalClock clock;
  clock.earliest = {.year = 2028, .month = 2, .day = 29, .hour = 23, .minute = 58, .second = 1};
  screen.device.UseWallClock(&clock);
  screen.Open();
  screen.Select(1);
  screen.Select(4);
  EXPECT_EQ(screen.session.TheMenu().Mark(), 59U);
  screen.Select(1);  // Wrap to minute zero.
  screen.Select(1);  // Try to set 23:00.
  EXPECT_EQ(clock.writes, 0);
  EXPECT_EQ(screen.Text(5).value, "Earliest 2028-02-29 23:59");
  screen.Press(Action::kPrevious);
  screen.Select(0);
  screen.Press(Action::kPrevious);
  screen.Select(0);  // 23:59 again.
  clock.result = LocalClock::Status::kBadTime;
  screen.Select(1);
  EXPECT_EQ(screen.Text(5).value, "Invalid time");
  clock.result = LocalClock::Status::kNoAnswer;
  screen.Select(0);
  EXPECT_EQ(screen.Text(5).value, "No answer");
  clock.result = LocalClock::Status::kNotSet;
  screen.Select(0);
  EXPECT_EQ(screen.Rows(screen.session.TheMenu().List()),
            (std::vector<std::string>{"Year / 2028", "Month / 02", "Day / 29", "Hour (24-hour) / 23", "Minute / 59",
                                      "Set clock / Save failed"}));
  clock.result = LocalClock::Status::kOk;
  screen.Select(0);
  EXPECT_EQ(clock.writes, 4);
  EXPECT_EQ(clock.reads, 1);
  EXPECT_EQ(screen.Title(), "Settings");
}

}  // namespace
