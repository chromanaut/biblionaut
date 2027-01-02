#include "ui/panel_cycle.h"

#include <gtest/gtest.h>

#include <cstddef>
#include <string>
#include <vector>

#include "core/byte_map.h"
#include "desk_fixture.h"
#include "display_fakes.h"
#include "stream_fakes.h"
#include "ui/actions.h"
#include "ui/desk.h"
#include "ui/glyph_panel.h"
#include "ui/screen_input.h"

namespace {

using bn::ui::GlyphPanel;
using bn::ui::PanelCycle;
using Op = bn::test::FakeDisplay::Op;
using Turn = GlyphPanel::Turn;

struct Cycle {
  Cycle() {
    EXPECT_TRUE(desk.Start(device.stream, "shelf"));
    EXPECT_TRUE(desk.ChooseFaces(8));
    cycle.Begin();
  }
  // Shows a page with grays: the letter y is gray in the faces of the tests.
  void Show() {
    desk.drawer.DrawNote("a note", "say", desk.panel, 8);
    cycle.Show(GlyphPanel::Change::kTurn);
  }
  // Runs turns until the panel has shown the page or has failed. Each refresh
  // ends immediately.
  Turn Finish(bool hurry = false) {
    for (int turn = 0; turn < 1000; ++turn) {
      device.display.busy = false;
      const Turn did = cycle.Follow(device.clock.NowUs(), input, hurry);
      if (did == Turn::kShown || did == Turn::kFailed) {
        return did;
      }
    }
    ADD_FAILURE() << "never shown";
    return Turn::kIdle;
  }
  void Press() { EXPECT_TRUE(input.Push({.action = bn::ui::Action::kSelect})); }
  std::vector<std::string> Lines() const { return bn::test::TextLines(device.sink.received); }

  bn::test::DeskFixture device;
  bn::core::MemoryByteMap map{device.image};
  bn::ui::Desk desk{device.planes, device.clock, map};
  bn::ui::ScreenInput input;
  PanelCycle cycle{desk, device.clock, device.stream, "shelf"};
};

TEST(PanelCycle, FollowsAPageUntilThePanelHasShownIt) {
  Cycle at;
  EXPECT_FALSE(at.cycle.Showing());
  EXPECT_FALSE(at.cycle.ReadyForTouch());
  at.Show();
  EXPECT_TRUE(at.cycle.Showing());
  EXPECT_EQ(at.Finish(), Turn::kShown);
  EXPECT_FALSE(at.cycle.Showing());
  EXPECT_TRUE(at.cycle.ReadyForTouch());
  EXPECT_GT(at.cycle.ShownAt(), 0U);
  EXPECT_LE(at.cycle.ShownAt(), at.device.clock.NowUs());
  EXPECT_TRUE(at.Lines().empty());
  // When the screen gets the desk again, a touch can act immediately.
  at.cycle.Begin();
  EXPECT_TRUE(at.cycle.ReadyForTouch());
}

TEST(PanelCycle, SkipsTheGraysForWhatWaits) {
  Cycle at;
  at.Show();
  EXPECT_EQ(at.Finish(), Turn::kShown);
  EXPECT_TRUE(at.desk.panel.GrayShown());
  // `hurry` is set.
  at.Show();
  EXPECT_EQ(at.Finish(true), Turn::kShown);
  EXPECT_FALSE(at.desk.panel.GrayShown());
  // A press waits.
  at.Press();
  at.Show();
  EXPECT_EQ(at.Finish(), Turn::kShown);
  EXPECT_FALSE(at.desk.panel.GrayShown());
  // A tap is waiting, but it landed before the panel showed the page. The cycle
  // drops it, and the panel shows the grays.
  EXPECT_EQ(at.input.Pop().action, bn::ui::Action::kSelect);
  at.input.DropTapsUntilShown();
  EXPECT_TRUE(at.input.Push({.press = {.atUs = at.device.clock.NowUs()}, .touch = true}));
  at.Show();
  EXPECT_EQ(at.Finish(), Turn::kShown);
  EXPECT_TRUE(at.desk.panel.GrayShown());
  EXPECT_TRUE(at.input.Empty());
  // A request to sleep waits. It discards the press.
  at.Press();
  at.Show();
  at.cycle.Sleep(at.input);
  ASSERT_TRUE(at.input.Empty());
  EXPECT_EQ(at.Finish(), Turn::kShown);
  EXPECT_FALSE(at.desk.panel.GrayShown());
}

TEST(PanelCycle, CountsTapsFromWhenThePageIsShownInBlackAndWhite) {
  Cycle at;
  at.input.DropTapsUntilShown();
  const auto tap = [&at] {
    EXPECT_TRUE(at.input.Push({.press = {.atUs = at.device.clock.NowUs()}, .touch = true}));
    return at.input.Ready();
  };
  at.Show();
  EXPECT_FALSE(tap());
  // Taps count once the refresh has ended, while the panel adds the grays.
  for (int turn = 0; turn < 1000 && at.desk.panel.ShownAtUs() == 0; ++turn) {
    EXPECT_FALSE(tap());
    at.device.display.busy = false;
    EXPECT_EQ(at.cycle.Follow(at.device.clock.NowUs(), at.input, false) == Turn::kFailed, false);
  }
  ASSERT_TRUE(at.cycle.Showing()) << "the page has no grays to show";
  EXPECT_TRUE(tap());
}

TEST(PanelCycle, DropsThePressesAtAFailureAndStartsAgainAtTheNext) {
  Cycle at;
  at.Show();
  at.Press();
  at.device.display.failWrites = true;
  EXPECT_EQ(at.Finish(), Turn::kFailed);
  EXPECT_TRUE(at.cycle.Down());
  EXPECT_FALSE(at.cycle.Showing());
  EXPECT_TRUE(at.cycle.ReadyForTouch()) << "a touch starts it again";
  EXPECT_TRUE(at.input.Empty());
  EXPECT_EQ(at.Lines(), std::vector<std::string>{"shelf: the panel failed, press a button to try again"});

  EXPECT_FALSE(at.cycle.TryAgain(at.input)) << "nobody has pressed anything";
  // The panel fails again.
  at.device.display.present = false;
  at.Press();
  EXPECT_FALSE(at.cycle.TryAgain(at.input));
  EXPECT_TRUE(at.cycle.Down());
  EXPECT_TRUE(at.input.Empty());
  at.device.display.present = true;
  at.device.display.failWrites = false;
  at.Press();
  EXPECT_TRUE(at.cycle.TryAgain(at.input));
  EXPECT_FALSE(at.cycle.Down());
  EXPECT_TRUE(at.input.Empty()) << "the press did nothing else";
  // A second tap, before the panel shows a page again, does nothing either.
  EXPECT_TRUE(at.input.Push({.press = {.atUs = at.device.clock.NowUs()}, .touch = true}));
  EXPECT_FALSE(at.input.Ready());
  at.Show();
  EXPECT_EQ(at.Finish(), Turn::kShown);
  EXPECT_TRUE(at.input.Push({.press = {.atUs = at.device.clock.NowUs()}, .touch = true}));
  EXPECT_TRUE(at.input.Ready());
}

TEST(PanelCycle, ShowsABandBeforeItPutsThePanelToSleep) {
  Cycle at;
  at.Show();
  at.Press();
  at.cycle.Sleep(at.input);
  EXPECT_TRUE(at.input.Empty());
  EXPECT_FALSE(at.cycle.Awake());
  EXPECT_TRUE(at.cycle.SleepAsked());
  EXPECT_EQ(at.Finish(), Turn::kShown);
  const std::size_t refreshed = at.device.display.Count(Op::kRefresh);
  at.device.display.busy = false;
  at.cycle.SleepStep("asleep", 8);
  EXPECT_TRUE(at.cycle.Showing());
  EXPECT_FALSE(at.cycle.SleepAsked());
  EXPECT_FALSE(at.cycle.Resting());
  // A second request does not start over.
  at.cycle.Sleep(at.input);
  EXPECT_FALSE(at.cycle.SleepAsked());
  EXPECT_EQ(at.Finish(), Turn::kShown);
  EXPECT_EQ(at.device.display.Count(Op::kRefresh), refreshed + 1);
  EXPECT_EQ(at.device.display.Count(Op::kSleep), 0U);
  for (int turn = 0; turn < 100 && !at.cycle.Resting(); ++turn) {
    at.device.display.busy = false;
    at.cycle.SleepStep("asleep", 8);
  }
  EXPECT_TRUE(at.cycle.Resting());
  EXPECT_EQ(at.device.display.Count(Op::kSleep), 1U);
  at.cycle.Begin();
  EXPECT_TRUE(at.cycle.Awake());
}

TEST(PanelCycle, RestsAtOnceWhereThePanelIsDownOrThereIsNothingToDraw) {
  Cycle at;
  at.Show();
  at.device.display.failWrites = true;
  EXPECT_EQ(at.Finish(), Turn::kFailed);
  at.cycle.Sleep(at.input);
  EXPECT_FALSE(at.cycle.Resting());
  EXPECT_FALSE(at.cycle.TryAgain(at.input));
  EXPECT_TRUE(at.cycle.Resting());

  at.cycle.Begin();
  EXPECT_FALSE(at.cycle.Down());
  at.cycle.GiveUp();
  EXPECT_TRUE(at.cycle.Resting());
}

TEST(PanelCycle, CanLeaveThePageAsItIsToSleep) {
  Cycle at;
  at.Show();
  EXPECT_EQ(at.Finish(), Turn::kShown);
  const std::size_t refreshed = at.device.display.Count(Op::kRefresh);
  at.cycle.Sleep(at.input);
  at.cycle.SkipBand();
  for (int turn = 0; turn < 100 && !at.cycle.Resting(); ++turn) {
    at.device.display.busy = false;
    at.cycle.SleepStep("asleep", 8);
  }
  EXPECT_TRUE(at.cycle.Resting());
  EXPECT_EQ(at.device.display.Count(Op::kRefresh), refreshed);
}

}  // namespace
