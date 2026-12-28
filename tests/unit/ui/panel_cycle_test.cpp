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
  // Shows a page with grays: a y is gray in the tests' faces.
  void Show() {
    desk.drawer.DrawNote("a note", "say", desk.panel, 8);
    cycle.Show(GlyphPanel::Change::kTurn);
  }
  // Runs turns, with each refresh done at once, until the panel does something
  // that ends the page, and returns it.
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
  std::vector<std::string> Lines() const {
    std::vector<std::string> lines;
    for (const bn::test::StreamItem& item : bn::test::ParseStream(device.sink.received)) {
      if (item.isFrame && item.type == bn::core::FrameType::kText) {
        lines.push_back(item.Text());
      }
    }
    return lines;
  }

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
  // The next time that the screen has the desk, a touch can come at once.
  at.cycle.Begin();
  EXPECT_TRUE(at.cycle.ReadyForTouch());
}

TEST(PanelCycle, SkipsTheGraysForWhatWaits) {
  Cycle at;
  at.Show();
  EXPECT_EQ(at.Finish(), Turn::kShown);
  EXPECT_TRUE(at.desk.panel.GrayShown());
  // What the screen says is due.
  at.Show();
  EXPECT_EQ(at.Finish(true), Turn::kShown);
  EXPECT_FALSE(at.desk.panel.GrayShown());
  // A press.
  at.Press();
  at.Show();
  EXPECT_EQ(at.Finish(), Turn::kShown);
  EXPECT_FALSE(at.desk.panel.GrayShown());
  // Sleep, which drops the press.
  at.Show();
  at.cycle.Sleep(at.input);
  ASSERT_TRUE(at.input.Empty());
  EXPECT_EQ(at.Finish(), Turn::kShown);
  EXPECT_FALSE(at.desk.panel.GrayShown());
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
  // It may fail again.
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
  at.Show();
  EXPECT_EQ(at.Finish(), Turn::kShown);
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
  // Asking once more begins nothing again.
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
