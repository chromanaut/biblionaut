#include "reader/settings_screen.h"

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <string>
#include <vector>

#include "core/byte_map.h"
#include "core/input.h"
#include "core/light.h"
#include "core/slot_file.h"
#include "display_fakes.h"
#include "haptics_fakes.h"
#include "light_fakes.h"
#include "reader/app.h"
#include "reader/card_paths.h"
#include "reader/device_menu.h"
#include "reader/library_tabs.h"
#include "reader/reader_settings.h"
#include "reader/settings_file.h"
#include "reader/settings_session.h"
#include "ui/control_menu.h"
#include "ui/desk.h"
#include "ui/menu.h"
#include "ui/menu_drawer.h"
#include "ui/part_spots.h"
#include "viewer_fixture.h"

namespace {

using bn::core::Button;
using bn::core::InputEventKind;
using bn::reader::DeviceMenu;
using bn::reader::ReaderSettings;
using bn::reader::SettingsScreen;
using bn::reader::SleepScreen;
using Op = bn::test::FakeDisplay::Op;

// The settings' screen of a device with a light and a vibration motor, at a desk of
// its own, over a card without settings.
struct Settings {
  Settings() {
    EXPECT_TRUE(desk.Start(device.stream, "settings"));
    light.level = bn::core::LightAt(40);
    session.Device().UseLight(&light);
    session.Device().UseHaptics(&haptics);
    EXPECT_FALSE(session.Read());
  }

  void Enter(bool touch = false, bool hints = true) {
    screen.Enter(8, touch, hints);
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
  // How far down the middle of the row `row` of the list shown is, in thousandths.
  std::uint16_t RowAt(std::size_t row) const {
    const bn::ui::PartSpots::Row& spot = Lists().Spots().parts.rows.at(row);
    return static_cast<std::uint16_t>((spot.top + spot.bottom) * 500 / desk.panel.PageHeight());
  }
  // Runs turns, with each refresh done at once, until the screen has nothing to do.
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
  // Runs turns until the panel begins a refresh, which goes on until the test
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
  // The rows shown, each its label and, after slashes, its second line and value.
  std::vector<std::string> Rows() const {
    std::vector<std::string> rows;
    for (std::size_t row = 0; row < screen.Menu().Count(); ++row) {
      const bn::ui::MenuText text = screen.Menu().TextAt(row);
      std::string line = text.label;
      for (const std::string& more : {text.second, text.value}) {
        line += more.empty() || more == bn::ui::MenuText::kOpens ? "" : " / " + more;
      }
      rows.push_back(line);
    }
    return rows;
  }
  // The settings on the card.
  std::expected<ReaderSettings, bn::core::SlotStatus> OnCard() {
    bn::reader::SettingsFile file(device.storage);
    return file.Read(bn::reader::kSettingsPath);
  }

  bn::test::viewer::Fixture device;
  bn::core::MemoryByteMap map{device.image};
  bn::ui::Desk desk{device.planes, device.clock, map};
  bn::test::FakeLight light;
  bn::test::FakeHaptics haptics;
  bool savedBefore = false;  // Whether the card had settings as the last refresh began.
  bn::reader::SettingsSession session{device.storage, device.clock, device.stream};
  SettingsScreen screen{desk, session, device.clock, device.stream};
};

TEST(SettingsScreen, ListsTheDevicesSettingsUnderTheTabs) {
  Settings at;
  at.Enter();
  EXPECT_EQ(at.Rows(), (std::vector<std::string>{"Sleep screen / The book's cover", "Light / 40", "Turn light off",
                                                 "Vibration / On"}));
  EXPECT_EQ(at.screen.Menu().Title(), "Settings");
  EXPECT_EQ(at.screen.Menu().Mark(), 0U);
  const bn::ui::MenuDrawer::Frame frame = at.Lists().ListFrame();
  ASSERT_EQ(frame.tabs.names.size(), 3U);
  EXPECT_EQ(frame.tabs.names[frame.tabs.shown], "Settings");
  EXPECT_FALSE(frame.title);
  const bn::ui::MenuSource& source = at.Lists().TheMenu().Source();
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
  // The rest of the record is what a start without settings has.
  EXPECT_EQ(at.OnCard()->Book(), "");
  EXPECT_FALSE(at.OnCard()->bodySize.Valid());
  EXPECT_FALSE(at.OnCard()->light);
  EXPECT_FALSE(at.screen.WorkWaiting());
  at.Settle();
  EXPECT_EQ(at.device.LinesThatBegin("book: its settings are saved").size(), 1U);

  // Choosing it again writes nothing.
  at.Go(Button::kConfirm);
  at.Go(Button::kConfirm);
  EXPECT_EQ(at.screen.Menu().Title(), "Settings");
  EXPECT_EQ(at.device.LinesThatBegin("book: its settings are saved").size(), 1U);
}

TEST(SettingsScreen, StaysOnTheListWhenItSwitchesTheLight) {
  Settings at;
  at.Enter();
  at.Go(Button::kDown);
  at.Go(Button::kDown);
  at.Go(Button::kConfirm);
  EXPECT_FALSE(at.screen.Done());
  EXPECT_EQ(at.light.level, 0U);
  EXPECT_EQ(at.Rows()[2], "Turn light on");
  EXPECT_EQ(at.screen.Menu().Mark(), 2U);
  at.Go(Button::kConfirm);
  EXPECT_EQ(at.light.level, bn::core::LightAt(40));
  EXPECT_EQ(at.Rows()[2], "Turn light off");
}

TEST(SettingsScreen, FollowsTheLightsKey) {
  Settings at;
  at.Enter();
  const std::size_t refreshes = at.device.display.Count(Op::kRefresh);
  at.session.Device().LightSwitched(at.light.Toggle());
  at.Settle();
  EXPECT_EQ(at.Rows()[2], "Turn light on");
  EXPECT_EQ(at.device.display.Count(Op::kRefresh), refreshes + 1);
  // A list that does not say where the light is stays as it is.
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

  // A finger moves the slider too, and lets it go.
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
    EXPECT_FALSE(at.screen.Touched());
    EXPECT_EQ(at.screen.TabAsked(),
              button == Button::kRight ? bn::reader::LibraryTab::kStats : bn::reader::LibraryTab::kLibrary);
    // The desk is free, and the press after that one belongs to the next tab.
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
  tapped.Enter(true, false);
  EXPECT_FALSE(tapped.Lists().ListFrame().mark);
  tapped.Tap(500, 5);
  EXPECT_FALSE(tapped.screen.Done()) << "its own tab";
  tapped.Tap(250, 5);
  EXPECT_TRUE(tapped.screen.Done());
  EXPECT_TRUE(tapped.screen.Touched());

  Settings swiped;
  swiped.Enter(true, false);
  swiped.Finger(InputEventKind::kTouch, 20, 500);
  swiped.Finger(InputEventKind::kTouchLift, 600, 510);
  swiped.Settle();
  EXPECT_TRUE(swiped.screen.Done());
}

TEST(SettingsScreen, GoesBackFromAListToTheSettingsAndHasBackThereForAFinger) {
  Settings at;
  at.Enter(true, false);
  EXPECT_FALSE(at.Lists().Spots().parts.Has(bn::ui::PartSpots::Part::kBack));
  at.Tap(500, at.RowAt(3));
  EXPECT_EQ(at.screen.Menu().Title(), "Vibration");
  ASSERT_TRUE(at.Lists().Spots().parts.Has(bn::ui::PartSpots::Part::kBack));
  // The buttons that go from tab to tab do nothing here but show the mark.
  at.Go(Button::kLeft);
  at.Go(Button::kLeft);
  EXPECT_FALSE(at.screen.Done());
  EXPECT_EQ(at.screen.Menu().Title(), "Vibration");
  at.Tap(995, 5);
  EXPECT_FALSE(at.screen.Done());
  EXPECT_EQ(at.screen.Menu().Title(), "Settings");
  at.Tap(500, at.RowAt(3));
  at.Tap(500, at.RowAt(1));
  EXPECT_EQ(at.screen.Menu().Title(), "Settings");
  EXPECT_FALSE(at.haptics.On());
  EXPECT_EQ(at.Rows()[3], "Vibration / Off");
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
  // On the light's page, whose buttons would act at once.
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
  // A key changes what the page would say. That waits too.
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
  EXPECT_EQ(at.Rows()[2], "Turn light on");
  at.Go(Button::kDown);
  EXPECT_EQ(at.screen.Menu().Mark(), 2U);
}

}  // namespace
