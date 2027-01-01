#include "library/settings_screen.h"

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <vector>

#include "app/app.h"
#include "books/card_paths.h"
#include "core/byte_map.h"
#include "core/date_time.h"
#include "core/input.h"
#include "core/light.h"
#include "core/slot_file.h"
#include "core/wall_clock.h"
#include "display_fakes.h"
#include "haptics_fakes.h"
#include "library/library_tabs.h"
#include "light_fakes.h"
#include "settings/about.h"
#include "settings/device_menu.h"
#include "settings/reader_settings.h"
#include "settings/settings_file.h"
#include "settings/settings_session.h"
#include "ui/control_menu.h"
#include "ui/desk.h"
#include "ui/menu.h"
#include "ui/menu_drawer.h"
#include "ui/part_spots.h"
#include "viewer_fixture.h"

namespace {

using bn::core::Button;
using bn::core::InputEventKind;
using bn::reader::AboutDevice;
using bn::reader::DeviceMenu;
using bn::reader::ReaderSettings;
using bn::reader::SettingsScreen;
using bn::reader::SleepScreen;
using Op = bn::test::FakeDisplay::Op;

// The settings screen of a device with a light and a vibration motor. The card
// has no settings file.
struct Settings {
  Settings() {
    EXPECT_TRUE(desk.Start(device.stream, "settings"));
    light.level = bn::core::LightAt(40);
    session.Device().UseLight(&light);
    session.Device().UseHaptics(&haptics);
    EXPECT_FALSE(session.Read());
  }

  void Enter(bool hints = true) {
    screen.Enter(8, hints);
    Settle();
  }
  void Press(Button button) {
    screen.OnInput({.timeUs = device.clock.now, .button = button, .kind = InputEventKind::kPress});
    screen.OnInput({.timeUs = device.clock.now, .button = button, .kind = InputEventKind::kRelease});
  }
  void Go(Button button) {
    Press(button);
    Settle();
  }
  void Finger(InputEventKind kind, std::uint16_t across, std::uint16_t down) {
    screen.OnInput({.timeUs = device.clock.now, .kind = kind, .across = across, .down = down});
  }
  void Tap(std::uint16_t across, std::uint16_t down) {
    Finger(InputEventKind::kTouch, across, down);
    Finger(InputEventKind::kTouchLift, across, down);
    Settle();
  }
  // Returns the middle of the row `row`, in thousandths of the page's height.
  std::uint16_t RowAt(std::size_t row) const {
    const bn::ui::PartSpots::Row& spot = Lists().Spots().parts.rows.at(row);
    return static_cast<std::uint16_t>((spot.top + spot.bottom) * 500 / desk.panel.PageHeight());
  }
  // Runs turns until the screen is idle, done, or asleep. Each refresh ends
  // before the next turn.
  void Settle() {
    for (int turn = 0; turn < 5000; ++turn) {
      device.display.busy = false;
      screen.Tick();
      if (!screen.WorkWaiting()) {
        device.clock.now += bn::reader::App::kTurnPauseUs;
      }
      if (screen.Idle() || screen.Done() || screen.Resting()) {
        return;
      }
    }
    FAIL() << "the settings did not settle";
  }
  // Runs turns until the panel begins a refresh, which lasts until the test
  // clears `display.busy`.
  void TurnUntilRefreshing() {
    const std::size_t refreshes = device.display.Count(Op::kRefresh);
    for (int turn = 0; turn < 5000 && device.display.Count(Op::kRefresh) == refreshes; ++turn) {
      EXPECT_FALSE(screen.Idle());
      savedBefore = device.storage.Has(std::string(bn::reader::kSettingsPath));
      device.display.busy = false;
      screen.Tick();
    }
    ASSERT_TRUE(device.display.busy);
  }

  const bn::ui::MenuSession& Lists() const { return screen.Menu().Lists(); }
  // Returns the text of each row: its label, and then its second line and its
  // value, with slashes between them.
  std::vector<std::string> Rows() const {
    std::vector<std::string> rows;
    for (std::size_t row = 0; row < screen.Menu().Count(); ++row) {
      const bn::ui::MenuText text = screen.Menu().TextAt(row);
      std::string line = text.label;
      for (const std::string& more : {text.second, text.value}) {
        line += more.empty() ? "" : " / " + more;
      }
      rows.push_back(line);
    }
    return rows;
  }
  // Reads the settings from the card.
  std::expected<ReaderSettings, bn::core::SlotStatus> OnCard() {
    bn::reader::SettingsFile file(device.storage);
    return file.Read(bn::reader::kSettingsPath);
  }

  bn::test::viewer::Fixture device;
  bn::core::MemoryByteMap map{device.image};
  bn::ui::Desk desk{device.planes, device.clock, map};
  bn::test::FakeLight light;
  bn::test::FakeHaptics haptics;
  bool savedBefore = false;  // Whether the card had settings when the last refresh began.
  bn::reader::SettingsSession session{device.storage, device.clock, device.stream};
  AboutDevice about{.name = "Xteink X4", .serialNumber = "00:00:5E:00:53:01", .fonts = &desk.fonts};
  SettingsScreen screen{desk, session, about, device.clock, device.stream};
};

TEST(SettingsScreen, ListsTheDevicesSettingsUnderTheTabs) {
  Settings at;
  at.Enter();
  EXPECT_EQ(at.Rows(),
            (std::vector<std::string>{"Sleep screen / The book's cover", "Light / 40", "Vibration / On", "About"}));
  EXPECT_EQ(at.screen.Menu().Title(), "Settings");
  EXPECT_EQ(at.screen.Menu().Mark(), 0U);
  const bn::ui::MenuDrawer::Frame frame = at.Lists().ListFrame();
  ASSERT_EQ(frame.tabs.names.size(), 3U);
  EXPECT_EQ(frame.tabs.names[frame.tabs.shown], "Settings");
  EXPECT_FALSE(frame.title);
  const bn::ui::MenuSource& source = at.Lists().TheMenu().Source();
  EXPECT_EQ(source.MenuCount(DeviceMenu::kSleepScreens), 3U) << "About is in the first list alone";
  EXPECT_EQ(source.MenuLeave(DeviceMenu::kSettings), "Library");
  EXPECT_EQ(source.MenuLeave(DeviceMenu::kSleepScreens), "Back");
  EXPECT_EQ(source.MenuVerb(DeviceMenu::kSettings), "Open");
  EXPECT_EQ(source.MenuVerb(DeviceMenu::kSleepScreens), "Choose");
  EXPECT_TRUE(at.device.Said("settings: Settings, the mark on 1"));
  EXPECT_EQ(at.device.display.Count(Op::kRefresh), 1U);
  EXPECT_TRUE(at.screen.Idle());
  EXPECT_FALSE(at.screen.WorkWaiting());
  EXPECT_FALSE(at.device.storage.Has(std::string(bn::reader::kSettingsPath))) << "the reader has chosen nothing";
}

// A clock that keeps the time that Set() gives it.
class KeptClock final : public bn::core::WallClock {
 public:
  bn::core::DateTime now{.year = 2028, .month = 2, .day = 29, .hour = 23, .minute = 59, .second = 31};
  int writes = 0;

  bn::core::DateTime Earliest() noexcept override { return {.year = 2026, .month = 12, .day = 31}; }
  std::expected<bn::core::DateTime, bn::core::WallClockStatus> Read() noexcept override { return now; }
  bn::core::WallClockStatus Set(const bn::core::DateTime& time) noexcept override {
    ++writes;
    now = time;
    return bn::core::WallClockStatus::kOk;
  }
};

TEST(SettingsScreen, HasDateAndTimeLastAfterAbout) {
  Settings at;
  KeptClock clock;
  at.session.Device().UseWallClock(&clock);
  at.Enter();
  EXPECT_EQ(at.Rows(), (std::vector<std::string>{"Sleep screen / The book's cover", "Light / 40", "Vibration / On",
                                                 "About", "Date and time"}));

  // One press of Up moves the mark to Date and time. After the reader sets the
  // clock, the mark is on that row again.
  at.Go(Button::kUp);
  at.Go(Button::kConfirm);
  ASSERT_EQ(at.screen.Menu().Title(), "Date and time");
  at.Go(Button::kUp);
  at.Go(Button::kConfirm);
  EXPECT_EQ(clock.writes, 1);
  EXPECT_EQ(at.screen.Menu().Title(), "Settings");
  EXPECT_EQ(at.screen.Menu().Mark(), 4U);
  EXPECT_EQ(at.Rows().back(), "Date and time / Clock set");

  // The row above it opens About, and Back returns to that row.
  at.Go(Button::kUp);
  at.Go(Button::kConfirm);
  EXPECT_EQ(at.screen.Menu().Title(), "About");
  at.Go(Button::kBack);
  EXPECT_EQ(at.screen.Menu().Title(), "Settings");
  EXPECT_EQ(at.screen.Menu().Mark(), 3U);
}

TEST(SettingsScreen, SetsTheClockByTouchAlone) {
  Settings at;
  KeptClock clock;
  at.session.Device().UseWallClock(&clock);
  at.Enter(false);
  at.Tap(500, at.RowAt(4));
  ASSERT_EQ(at.screen.Menu().Title(), "Date and time");
  at.Tap(500, at.RowAt(4));
  ASSERT_EQ(at.screen.Menu().Title(), "Minute");
  // The minute in force is 59. The list's first page has minute 3.
  at.Tap(50, 990);
  while (at.Lists().TheMenu().ShownPage().first > 0) {
    at.Tap(50, 990);
  }
  at.Tap(500, at.RowAt(3));
  ASSERT_EQ(at.screen.Menu().Title(), "Date and time");
  EXPECT_EQ(clock.writes, 0);
  at.Tap(500, at.RowAt(5));
  EXPECT_EQ(clock.writes, 1);
  EXPECT_EQ(clock.now.minute, 3);
  EXPECT_EQ(at.screen.Menu().Title(), "Settings");
}

TEST(SettingsScreen, HasSleepBetweenAboutAndDateAndTimeIfItIsOffered) {
  Settings at;
  KeptClock clock;
  at.session.Device().UseWallClock(&clock);
  at.session.Device().OfferSleep(true);
  at.Enter();
  EXPECT_EQ(at.Rows(), (std::vector<std::string>{"Sleep screen / The book's cover", "Light / 40", "Vibration / On",
                                                 "About", "Sleep / On battery only", "Date and time"}));
  // The rows above and below Sleep still open their lists.
  at.Go(Button::kUp);
  at.Go(Button::kConfirm);
  EXPECT_EQ(at.screen.Menu().Title(), "Date and time");
  at.Go(Button::kBack);
  at.Go(Button::kUp);
  at.Go(Button::kUp);
  at.Go(Button::kConfirm);
  EXPECT_EQ(at.screen.Menu().Title(), "About");
  EXPECT_FALSE(at.session.Device().SleepRequested());
}

// The settings of a device whose power key only wakes it, after a tap on Sleep.
// The application has taken the request.
struct SleepTapped : Settings {
  SleepTapped() : refreshes(EnterWithSleep()) {
    const std::uint16_t sleep = RowAt(4);
    Finger(InputEventKind::kTouch, 500, sleep);
    Finger(InputEventKind::kTouchLift, 500, sleep);
    screen.Tick();
    EXPECT_TRUE(session.Device().TakeSleepRequest());
  }

  std::size_t refreshes;  // Before the tap.

 private:
  // Shows the settings, and returns the number of refreshes until then.
  std::size_t EnterWithSleep() {
    session.Device().OfferSleep(true);
    Enter(false);
    return device.display.Count(Op::kRefresh);
  }
};

TEST(SettingsScreen, RefreshesThePanelOnlyForTheSleepScreenAfterATapOnSleep) {
  SleepTapped at;
  at.screen.Sleep();
  at.Settle();
  EXPECT_TRUE(at.screen.Resting());
  EXPECT_EQ(at.device.display.Count(Op::kRefresh), at.refreshes + 1);
  EXPECT_EQ(at.device.display.Count(Op::kSleep), 1U);
}

TEST(SettingsScreen, StaysOpenIfTheApplicationRefusesToSleep) {
  SleepTapped at;
  at.Settle();
  EXPECT_TRUE(at.screen.Idle());
  EXPECT_FALSE(at.screen.Done());
  EXPECT_EQ(at.screen.Menu().Title(), "Settings");
  EXPECT_FALSE(at.session.Device().SleepRequested());
  EXPECT_EQ(at.device.display.Count(Op::kSleep), 0U);
  EXPECT_FALSE(at.device.storage.Has(std::string(bn::reader::kSettingsPath))) << "the reader has chosen nothing";
}

TEST(SettingsScreen, OpensAboutFromTheLastRowWithoutAClockAndWritesNothing) {
  Settings at;
  at.Enter();
  at.Go(Button::kUp);
  ASSERT_EQ(at.screen.Menu().Mark(), at.screen.Menu().Count() - 1);
  at.Go(Button::kConfirm);
  EXPECT_EQ(at.screen.Menu().Title(), "About");
  EXPECT_TRUE(at.device.Said("settings: About, the mark on 1"));
  EXPECT_TRUE(at.Lists().ListFrame().title);
  EXPECT_TRUE(at.Lists().ListFrame().tabs.names.empty());

  // The rows, the headings and their appearance, and the license texts that the
  // projects' rows open.
  const bn::ui::MenuSource& source = at.Lists().TheMenu().Source();
  const std::uint16_t list = at.Lists().TheMenu().List();
  ASSERT_EQ(at.screen.Menu().Count(), bn::reader::AboutCount(at.about));
  std::size_t headings = 0;
  std::size_t licenses = 0;
  for (std::size_t row = 0; row < at.screen.Menu().Count(); ++row) {
    const bn::ui::MenuText text = source.MenuTextAt(list, row);
    const bn::ui::MenuText same = bn::reader::AboutTextAt(at.about, row);
    EXPECT_EQ(text.label, same.label);
    EXPECT_EQ(text.second, same.second);
    EXPECT_EQ(text.third, same.third);
    EXPECT_TRUE(text.labelBold) << "a plain heading would look like the rows' names";
    const bool opens = bn::reader::AboutLicenseAt(at.about, row).has_value();
    EXPECT_EQ(source.MenuItemAt(list, row).kind, opens ? bn::ui::MenuItem::Kind::kList : bn::ui::MenuItem::Kind::kText);
    EXPECT_EQ(text.opens, opens) << text.label;
    EXPECT_EQ(source.MenuProse(source.MenuItemAt(list, row).list), opens) << text.label;
    licenses += opens ? 1 : 0;
    EXPECT_EQ(source.MenuItemAt(list, row).heading, !source.MenuHeadingAt(list, row).text.empty());
    headings += source.MenuItemAt(list, row).heading ? 1 : 0;
  }
  EXPECT_EQ(headings, 2U);
  EXPECT_GT(licenses, 15U);
  EXPECT_FALSE(source.MenuProse(list));
  EXPECT_TRUE(source.MenuRepeatsHeadings(list));
  EXPECT_TRUE(source.MenuInvertsHeadings(list));
  EXPECT_FALSE(source.MenuSingleLine(list));
  EXPECT_EQ(source.MenuVerb(list), "");
  EXPECT_FALSE(source.MenuRepeatsHeadings(DeviceMenu::kSettings));
  EXPECT_FALSE(source.MenuInvertsHeadings(DeviceMenu::kSettings));

  // Select does nothing on the version's row, and Back returns to the About
  // row.
  at.Go(Button::kConfirm);
  EXPECT_EQ(at.screen.Menu().Title(), "About");
  at.Go(Button::kBack);
  EXPECT_FALSE(at.screen.Done());
  EXPECT_EQ(at.screen.Menu().Title(), "Settings");
  EXPECT_EQ(at.screen.Menu().Mark(), at.screen.Menu().Count() - 1);
  EXPECT_FALSE(at.device.storage.Has(std::string(bn::reader::kSettingsPath)));
}

TEST(SettingsScreen, OpensALicenseTextFromAboutAndTurnsItsPages) {
  Settings at;
  at.Enter();
  at.Go(Button::kUp);
  at.Go(Button::kConfirm);
  ASSERT_EQ(at.screen.Menu().Title(), "About");
  // The projects' rows come after the rows about the build and the device.
  const std::size_t first = bn::reader::AboutCount(at.about) - bn::reader::Acknowledgements().size();
  const bn::ui::MenuSource& source = at.Lists().TheMenu().Source();
  const std::uint16_t about = at.Lists().TheMenu().List();
  for (std::size_t row = 0; row < first; ++row) {
    EXPECT_EQ(source.MenuVerb(about), "") << row;
    at.Go(Button::kDown);
  }
  EXPECT_EQ(source.MenuVerb(about), "License");
  at.Go(Button::kConfirm);
  ASSERT_EQ(at.screen.Menu().Title(), "ESP-IDF");
  EXPECT_EQ(source.MenuVerb(at.Lists().TheMenu().List()), "");
  EXPECT_EQ(source.MenuLeave(at.Lists().TheMenu().List()), "Back");
  const std::size_t lines = at.screen.Menu().Count();
  ASSERT_GT(lines, 100U);
  EXPECT_TRUE(at.screen.Menu().TextAt(0).label.starts_with("Apache License"));
  const std::string shown = "settings: the license of ESP-IDF, " + std::to_string(lines) + " lines, from line ";
  EXPECT_TRUE(at.device.Said(shown + "1"));

  // Down and Right both turn the page, and select does nothing.
  at.Go(Button::kDown);
  const std::size_t second = at.screen.Menu().Mark();
  EXPECT_GT(second, 10U);
  EXPECT_TRUE(at.device.Said(shown + std::to_string(second + 1)));
  at.Go(Button::kRight);
  EXPECT_EQ(at.screen.Menu().Mark(), 2 * second);
  at.Go(Button::kConfirm);
  EXPECT_EQ(at.screen.Menu().Mark(), 2 * second);
  EXPECT_EQ(at.screen.Menu().Title(), "ESP-IDF");

  // Back returns to the project's row, and then to the About row.
  at.Go(Button::kBack);
  EXPECT_EQ(at.screen.Menu().Title(), "About");
  EXPECT_EQ(at.screen.Menu().Mark(), first);
  at.Go(Button::kBack);
  EXPECT_EQ(at.screen.Menu().Title(), "Settings");
  EXPECT_FALSE(at.screen.Done());
  EXPECT_FALSE(at.device.storage.Has(std::string(bn::reader::kSettingsPath)));
}

TEST(SettingsScreen, OpensALicenseTextAtATapOnItsRowAndTurnsItsPagesAtItsFoot) {
  Settings at;
  at.Enter(false);
  at.Tap(500, at.RowAt(at.screen.Menu().Count() - 1));
  ASSERT_EQ(at.screen.Menu().Title(), "About");
  const std::size_t first = bn::reader::AboutCount(at.about) - bn::reader::Acknowledgements().size();
  // The rows about the build and the device fill the first page.
  at.Tap(950, 990);
  const std::size_t top = at.Lists().TheMenu().ShownPage().first;
  ASSERT_LE(top, first);
  ASSERT_GT(top + at.Lists().Spots().parts.count, first);
  at.Tap(500, at.RowAt(first - top));
  ASSERT_EQ(at.screen.Menu().Title(), "ESP-IDF");
  EXPECT_GT(at.screen.Menu().Count(), 100U);
  EXPECT_EQ(at.Lists().Spots().parts.count, 0U) << "a line of the text is nothing to tap";
  at.Tap(500, 500);
  EXPECT_EQ(at.screen.Menu().Mark(), 0U);
  // A tap at the right of the footer turns the page.
  at.Tap(950, 990);
  EXPECT_GT(at.screen.Menu().Mark(), 10U);
  EXPECT_EQ(at.screen.Menu().Title(), "ESP-IDF");
}

TEST(SettingsScreen, WritesAChoiceToTheCardWhileThePanelShowsIt) {
  Settings at;
  at.Enter();
  at.Go(Button::kConfirm);
  EXPECT_EQ(at.screen.Menu().Title(), "Sleep screen");
  EXPECT_EQ(at.Lists().ListFrame().tabs.names.size(), 0U);
  at.Go(Button::kDown);
  at.Press(Button::kConfirm);
  at.TurnUntilRefreshing();
  EXPECT_EQ(at.Rows()[0], "Sleep screen / A band over the page");
  at.screen.Tick();
  ASSERT_TRUE(at.device.display.busy);
  EXPECT_FALSE(at.savedBefore) << "the refresh does not wait for the card";
  ASSERT_TRUE(at.OnCard());
  EXPECT_EQ(at.OnCard()->sleepScreen, SleepScreen::kBand);
  // The other settings have the values of a device without a settings file.
  EXPECT_EQ(at.OnCard()->Book(), "");
  EXPECT_FALSE(at.OnCard()->bodySize.Valid());
  EXPECT_FALSE(at.OnCard()->light);
  EXPECT_FALSE(at.screen.WorkWaiting());
  at.Settle();
  EXPECT_EQ(at.device.LinesThatBegin("book: its settings are saved").size(), 1U);

  // If the reader chooses the same setting again, the screen writes nothing.
  at.Go(Button::kConfirm);
  at.Go(Button::kConfirm);
  EXPECT_EQ(at.screen.Menu().Title(), "Settings");
  EXPECT_EQ(at.device.LinesThatBegin("book: its settings are saved").size(), 1U);
}

TEST(SettingsScreen, TogglesTheLightAtATapOnItsSwitchAndStaysOnTheList) {
  Settings at;
  // Toggling the light updates a settings file, but does not create one. This
  // choice creates the file.
  at.session.Device().ChooseSleepScreen(SleepScreen::kBand);
  at.Enter(false);
  const std::size_t refreshes = at.device.display.Count(Op::kRefresh);
  at.Tap(995, at.RowAt(1));
  EXPECT_FALSE(at.screen.Done());
  EXPECT_EQ(at.screen.Menu().Title(), "Settings");
  EXPECT_EQ(at.light.level, 0U);
  EXPECT_EQ(at.Rows()[1], "Light");
  EXPECT_EQ(at.screen.Menu().TextAt(1).switchOn, false);
  EXPECT_EQ(at.device.display.Count(Op::kRefresh), refreshes + 1);
  ASSERT_TRUE(at.OnCard());
  EXPECT_EQ(at.OnCard()->lightOn, false);
  at.Tap(995, at.RowAt(1));
  EXPECT_EQ(at.light.level, bn::core::LightAt(40));
  EXPECT_EQ(at.Rows()[1], "Light / 40");
  EXPECT_EQ(at.screen.Menu().TextAt(1).switchOn, true);
  EXPECT_EQ(at.device.display.Count(Op::kRefresh), refreshes + 2);
  EXPECT_EQ(at.OnCard()->lightOn, true);

  // A tap on the rest of the row opens the light's page.
  at.Tap(500, at.RowAt(1));
  EXPECT_EQ(at.screen.Menu().Title(), "Light");
  EXPECT_EQ(at.light.level, bn::core::LightAt(40));
}

TEST(SettingsScreen, FollowsTheLightsKey) {
  Settings at;
  at.Enter();
  const std::size_t refreshes = at.device.display.Count(Op::kRefresh);
  at.session.Device().LightSwitched(at.light.Toggle());
  at.Settle();
  EXPECT_EQ(at.screen.Menu().TextAt(1).switchOn, false);
  EXPECT_EQ(at.device.display.Count(Op::kRefresh), refreshes + 1);
  // The screen does not draw a list again if it does not show the light's
  // state.
  at.Go(Button::kConfirm);
  at.session.Device().LightSwitched(at.light.Toggle());
  at.Settle();
  EXPECT_EQ(at.device.display.Count(Op::kRefresh), refreshes + 2);
}

TEST(SettingsScreen, MovesASliderWhileThePanelRefreshesAndSavesItOnceItsPageCloses) {
  Settings at;
  at.Enter();
  at.Go(Button::kDown);
  at.Go(Button::kConfirm);
  EXPECT_EQ(at.screen.Menu().Title(), "Light");
  EXPECT_EQ(at.Rows(), std::vector<std::string>{"Brightness / 40"});
  at.Press(Button::kRight);
  at.TurnUntilRefreshing();
  at.Press(Button::kRight);
  at.Press(Button::kRight);
  EXPECT_EQ(at.light.level, bn::core::LightAt(55)) << "each press counts at once";
  at.Settle();
  EXPECT_EQ(at.Rows(), std::vector<std::string>{"Brightness / 55"});
  EXPECT_FALSE(at.device.storage.Has(std::string(bn::reader::kSettingsPath)));

  // A finger also moves the slider.
  const std::uint16_t row = [&at] {
    const bn::ui::PartSpots::Row& spot = at.screen.Menu().Page().Spots().rows[0];
    return static_cast<std::uint16_t>((spot.top + spot.bottom) * 500 / at.desk.panel.PageHeight());
  }();
  at.Finger(InputEventKind::kTouch, 500, row);
  at.Finger(InputEventKind::kTouchMove, 990, row);
  EXPECT_EQ(at.light.level, bn::core::LightAt(100));
  at.Finger(InputEventKind::kTouchLift, 990, row);
  at.Settle();
  EXPECT_EQ(at.Rows(), std::vector<std::string>{"Brightness / 100"});
  EXPECT_FALSE(at.device.storage.Has(std::string(bn::reader::kSettingsPath)));

  at.Go(Button::kBack);
  EXPECT_FALSE(at.screen.Done());
  EXPECT_EQ(at.Rows()[1], "Light / 100");
  ASSERT_TRUE(at.OnCard());
  EXPECT_EQ(at.OnCard()->light, 100);
  EXPECT_EQ(at.device.LinesThatBegin("book: its settings are saved").size(), 1U);
}

TEST(SettingsScreen, LeavesForTheRequestedTabOrBackToTheLibrary) {
  for (const Button button : {Button::kBack, Button::kLeft, Button::kRight}) {
    Settings at;
    at.Enter();
    at.Press(button);
    at.Press(Button::kDown);
    at.Settle();
    EXPECT_TRUE(at.screen.Done());
    EXPECT_FALSE(at.screen.WorkWaiting());
    EXPECT_EQ(at.screen.TabAsked(),
              button == Button::kRight ? bn::reader::LibraryTab::kStats : bn::reader::LibraryTab::kLibrary);
    // The desk is free, and the next tab receives the press that came after the
    // reader left.
    EXPECT_TRUE(at.desk.panel.Glyphs().empty());
    EXPECT_EQ(at.desk.fonts.Held(), 0U);
    const std::optional<bn::core::InputEvent> next = at.screen.NextInput();
    if (!next) {
      FAIL() << "the press is lost";
    }
    EXPECT_EQ(next->button, Button::kDown);
    EXPECT_FALSE(at.screen.NextInput());
  }
}

TEST(SettingsScreen, LeavesForTheLibraryAtATapOnItsTabAndAtASwipeFromTheEdge) {
  Settings tapped;
  tapped.Enter(false);
  EXPECT_FALSE(tapped.Lists().ListFrame().mark);
  tapped.Tap(500, 5);
  EXPECT_FALSE(tapped.screen.Done()) << "its own tab";
  tapped.Tap(250, 5);
  EXPECT_TRUE(tapped.screen.Done());

  Settings swiped;
  swiped.Enter(false);
  swiped.Finger(InputEventKind::kTouch, 20, 500);
  swiped.Finger(InputEventKind::kTouchLift, 600, 510);
  swiped.Settle();
  EXPECT_TRUE(swiped.screen.Done());
}

TEST(SettingsScreen, GoesBackFromAListToTheSettingsAndHasBackThereForAFinger) {
  Settings at;
  at.Enter(false);
  EXPECT_FALSE(at.Lists().Spots().parts.Has(bn::ui::PartSpots::Part::kBack));
  at.Tap(500, at.RowAt(2));
  EXPECT_EQ(at.screen.Menu().Title(), "Vibration");
  ASSERT_TRUE(at.Lists().Spots().parts.Has(bn::ui::PartSpots::Part::kBack));
  // In this list, the buttons that change tabs only show the mark.
  at.Go(Button::kLeft);
  at.Go(Button::kLeft);
  EXPECT_FALSE(at.screen.Done());
  EXPECT_EQ(at.screen.Menu().Title(), "Vibration");
  at.Tap(5, 5);
  EXPECT_FALSE(at.screen.Done());
  EXPECT_EQ(at.screen.Menu().Title(), "Settings");
  at.Tap(500, at.RowAt(2));
  at.Tap(500, at.RowAt(1));
  EXPECT_EQ(at.screen.Menu().Title(), "Settings");
  EXPECT_FALSE(at.haptics.On());
  EXPECT_EQ(at.Rows()[2], "Vibration / Off");
  ASSERT_TRUE(at.OnCard());
  EXPECT_EQ(at.OnCard()->vibration, false);
}

TEST(SettingsScreen, TakesTheMarkAwayAtATouchThatDoesNothingElse) {
  Settings at;
  at.Enter();
  const std::size_t refreshes = at.device.display.Count(Op::kRefresh);
  EXPECT_TRUE(at.Lists().ListFrame().mark);
  at.Tap(500, 5);
  EXPECT_FALSE(at.Lists().ListFrame().mark);
  EXPECT_EQ(at.device.display.Count(Op::kRefresh), refreshes + 1);
  at.Tap(500, 5);
  EXPECT_EQ(at.device.display.Count(Op::kRefresh), refreshes + 1);
  EXPECT_FALSE(at.screen.Done());
}

TEST(SettingsScreen, ShowsOneListForThePressesThatWaited) {
  Settings at;
  at.Enter();
  const std::size_t refreshes = at.device.display.Count(Op::kRefresh);
  at.Press(Button::kDown);
  at.Press(Button::kDown);
  at.Press(Button::kDown);
  at.Settle();
  EXPECT_EQ(at.screen.Menu().Mark(), 3U);
  EXPECT_EQ(at.device.display.Count(Op::kRefresh), refreshes + 1);
}

TEST(SettingsScreen, KeepsATouchForTheListThatAPressBeforeItOpens) {
  Settings at;
  at.Enter();
  at.Go(Button::kConfirm);
  const std::uint16_t band = at.RowAt(1);
  at.Go(Button::kBack);
  at.Press(Button::kConfirm);
  at.Tap(500, band);
  EXPECT_EQ(at.screen.Menu().Title(), "Settings");
  EXPECT_EQ(at.Rows()[0], "Sleep screen / A band over the page");
}

TEST(SettingsScreen, SleepsUnderABandAndTakesNoMorePresses) {
  Settings at;
  at.Enter();
  // Open the light's page, where a press normally acts immediately.
  at.Go(Button::kDown);
  at.Go(Button::kConfirm);
  const std::size_t refreshes = at.device.display.Count(Op::kRefresh);
  at.screen.Sleep();
  EXPECT_TRUE(at.screen.Sleeping());
  EXPECT_FALSE(at.screen.Idle());
  EXPECT_TRUE(at.screen.WorkWaiting());
  at.Press(Button::kRight);
  at.Press(Button::kBack);
  at.Settle();
  EXPECT_EQ(at.light.level, bn::core::LightAt(40));
  EXPECT_TRUE(at.screen.Resting());
  EXPECT_FALSE(at.screen.Done());
  EXPECT_FALSE(at.screen.WorkWaiting());
  EXPECT_EQ(at.device.display.Count(Op::kRefresh), refreshes + 1);
  EXPECT_EQ(at.device.display.Count(Op::kSleep), 1U);
}

TEST(SettingsScreen, DrawsItsPageAgainAtThePressAfterThePanelFailed) {
  Settings at;
  at.Enter();
  at.device.display.failWrites = true;
  at.Press(Button::kDown);
  for (int turn = 0; turn < 20; ++turn) {
    at.screen.Tick();
  }
  ASSERT_TRUE(at.device.Said("settings: the panel failed, press a button to try again"));
  EXPECT_FALSE(at.screen.WorkWaiting()) << "it waits for a press";
  // The light's key changes the text of a row, but the screen does not draw the
  // change before a press.
  at.session.Device().LightSwitched(at.light.Toggle());
  at.screen.Tick();
  EXPECT_FALSE(at.screen.WorkWaiting());
  at.device.display.failWrites = false;
  at.Press(Button::kConfirm);
  EXPECT_TRUE(at.screen.WorkWaiting());
  at.Settle();
  EXPECT_TRUE(at.screen.Idle());
  EXPECT_EQ(at.screen.Menu().Title(), "Settings") << "the press only started the panel";
  EXPECT_EQ(at.screen.Menu().Mark(), 1U);
  EXPECT_EQ(at.screen.Menu().TextAt(1).switchOn, false);
  at.Go(Button::kDown);
  EXPECT_EQ(at.screen.Menu().Mark(), 2U);
}

}  // namespace
