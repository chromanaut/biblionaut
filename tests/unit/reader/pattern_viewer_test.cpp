#include "reader/pattern_viewer.h"

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>
#include <vector>

#include "display_fakes.h"
#include "draw/test_pattern.h"
#include "hw/plane_controller.h"
#include "hw/plane_panel.h"
#include "hw/trace_ids.h"
#include "reader/trace_ids.h"
#include "trace_fakes.h"

namespace {

using bn::core::Button;
using bn::core::InputEventKind;
using bn::core::RefreshMode;
using bn::hw::DisplayPlane;
using bn::reader::PatternViewer;
using bn::test::FakeDisplay;
using Op = bn::test::FakeDisplay::Op;

// One picture of the test pattern, as a whole plane.
std::vector<std::uint8_t> Picture(const FakeDisplay& display, int picture) {
  std::vector<std::uint8_t> bits(display.size.RowBytes() * display.size.height);
  bn::draw::TestPattern(display.size.width, display.size.height, static_cast<std::uint8_t>(picture))
      .RenderRows(0, bits);
  return bits;
}

// The viewer, on a panel (bn::hw::PlanePanel) over a controller that
// finishes each request as soon as the test lets it (`display`).
struct ViewerFixture {
  ViewerFixture() { display.present = true; }

  void Press(Button button) { viewer.OnInput({.timeUs = clock.now, .button = button, .kind = InputEventKind::kPress}); }

  // Lets the panel finish its current work, then runs a turn of the viewer.
  void FinishBusy() {
    display.busy = false;
    viewer.Tick();
  }

  // Runs turns of the viewer, with the panel finishing at once whatever it
  // starts, until the viewer requests nothing more of the panel.
  void Settle() {
    for (int turn = 0; turn < 32; ++turn) {
      const std::size_t before = display.calls.size();
      display.busy = false;
      viewer.Tick();
      if (display.calls.size() == before && !display.busy && !panel.Busy()) {
        return;
      }
    }
  }

  // Starts the viewer, and lets it show its first picture and write the next
  // one ahead.
  void StartAndSettle() {
    viewer.Start();
    Settle();
    seen = display.calls.size();
  }

  // Lets the two seconds pass and the voltages go off, and lets the panel and
  // the viewer respond to that.
  void Pause() {
    clock.now += PatternViewer::kPowerOffAfterUs;
    Settle();
  }

  // The calls made since the last time a test requested them.
  std::vector<FakeDisplay::Call> NewCalls() {
    std::vector<FakeDisplay::Call> calls(display.calls.begin() + static_cast<std::ptrdiff_t>(seen),
                                         display.calls.end());
    seen = display.calls.size();
    return calls;
  }

  // The refreshes among `calls`.
  static std::vector<FakeDisplay::Call> Refreshes(const std::vector<FakeDisplay::Call>& calls) {
    std::vector<FakeDisplay::Call> refreshes;
    for (const FakeDisplay::Call& call : calls) {
      if (call.op == Op::kRefresh) {
        refreshes.push_back(call);
      }
    }
    return refreshes;
  }

  bool Shows(int picture) const { return display.shown == Picture(display, picture); }

  bn::test::FakeClock clock;
  FakeDisplay display;
  bn::hw::PlanePanel panel{display, clock};
  PatternViewer viewer{panel, clock};
  std::size_t seen = 0;
};

// Expects `calls` to be the whole picture in 80-row bands, to one plane.
void ExpectSweep(std::span<const FakeDisplay::Call> calls, DisplayPlane plane) {
  ASSERT_EQ(calls.size(), 6u);
  for (std::size_t band = 0; band < calls.size(); ++band) {
    EXPECT_EQ(calls[band].op, Op::kWrite) << band;
    EXPECT_EQ(calls[band].plane, plane) << band;
    EXPECT_EQ(calls[band].firstRow, band * 80) << band;
    EXPECT_EQ(calls[band].rowCount, 80u) << band;
  }
}

// Expects `calls` to be the whole picture, each band to both planes in turn.
void ExpectSweepOfBothPlanes(std::span<const FakeDisplay::Call> calls) {
  ASSERT_EQ(calls.size(), 12u);
  for (std::size_t i = 0; i < calls.size(); ++i) {
    EXPECT_EQ(calls[i].op, Op::kWrite) << i;
    EXPECT_EQ(calls[i].plane, i % 2 == 0 ? DisplayPlane::kNew : DisplayPlane::kOld) << i;
    EXPECT_EQ(calls[i].firstRow, (i / 2) * 80) << i;
    EXPECT_EQ(calls[i].rowCount, 80u) << i;
  }
}

TEST(PatternViewer, DoesNothingUntilStartedAndFailsIfThePanelCannotBeSetUp) {
  ViewerFixture fixture;
  fixture.display.present = false;
  fixture.Press(Button::kDown);
  fixture.viewer.Tick();
  EXPECT_EQ(fixture.viewer.CurrentState(), PatternViewer::State::kNotStarted);
  EXPECT_TRUE(fixture.display.calls.empty());

  fixture.viewer.Start();
  EXPECT_EQ(fixture.viewer.CurrentState(), PatternViewer::State::kFailed);
  EXPECT_EQ(fixture.viewer.Picture(), 0);
  ASSERT_EQ(fixture.display.calls.size(), 1u);
  EXPECT_EQ(fixture.display.calls[0].op, Op::kStart);

  // And it stays that way, whatever is pressed.
  fixture.clock.now += 60'000'000;
  fixture.Press(Button::kDown);
  fixture.viewer.Tick();
  fixture.viewer.Start();
  EXPECT_EQ(fixture.display.calls.size(), 1u);
}

TEST(PatternViewer, ContainsNoBandOfThePictureBeforeItIsStarted) {
  // The band the pictures are drawn through is 8,000 bytes. The viewer is part
  // of the application whether or not it is what the panel shows, so the band
  // is not part of the viewer: Start() allocates it.
  EXPECT_LT(sizeof(PatternViewer), 1000u);
}

TEST(PatternViewer, ShowsTheFirstPictureWithAFullRefreshAndWritesTheSecondAhead) {
  ViewerFixture fixture;
  fixture.viewer.Start();
  EXPECT_EQ(fixture.viewer.CurrentState(), PatternViewer::State::kReady);
  EXPECT_EQ(fixture.viewer.Picture(), 1);
  fixture.Settle();

  const std::vector<FakeDisplay::Call> calls = fixture.NewCalls();
  ASSERT_GE(calls.size(), 14u);
  EXPECT_EQ(calls[0].op, Op::kStart);
  ExpectSweepOfBothPlanes(std::span(calls).subspan(1, 12));
  EXPECT_EQ(calls[13].op, Op::kRefresh);
  EXPECT_EQ(calls[13].mode, RefreshMode::kFull);
  EXPECT_TRUE(fixture.Shows(1));
  // The viewer writes the second ahead into the new-image plane.
  ExpectSweep(std::span(calls).subspan(14), DisplayPlane::kNew);
  EXPECT_EQ(fixture.display.Plane(DisplayPlane::kNew), Picture(fixture.display, 2));
}

TEST(PatternViewer, AnAutomaticTurnClosesTheRefreshMenuAndTheNextTapTurnsNormally) {
  ViewerFixture fixture;
  fixture.StartAndSettle();
  fixture.viewer.OnInput({.kind = InputEventKind::kTouch, .across = 500, .down = 30});
  fixture.viewer.OnInput({.kind = InputEventKind::kTouchLift, .across = 500, .down = 400});
  fixture.Settle();
  EXPECT_FALSE(fixture.Shows(1));
  EXPECT_EQ(fixture.viewer.Picture(), 1);
  fixture.viewer.Turn();
  fixture.Settle();
  EXPECT_TRUE(fixture.Shows(2));
  fixture.viewer.OnInput({.kind = InputEventKind::kTouch, .across = 500, .down = 500});
  fixture.Settle();
  EXPECT_TRUE(fixture.Shows(3));
}

TEST(PatternViewer, StartsOnlyTheRefreshOnDown) {
  ViewerFixture fixture;
  fixture.StartAndSettle();
  fixture.Press(Button::kDown);
  fixture.viewer.Tick();

  const std::vector<FakeDisplay::Call> calls = fixture.NewCalls();
  ASSERT_EQ(calls.size(), 1u);
  EXPECT_EQ(calls[0].op, Op::kRefresh);
  EXPECT_EQ(calls[0].mode, RefreshMode::kFast);
  EXPECT_EQ(fixture.viewer.Picture(), 2);
  EXPECT_TRUE(fixture.Shows(2));
}

TEST(PatternViewer, StepsForwardAndBackWithTheFourDirectionButtonsAndWrapsAround) {
  ViewerFixture fixture;
  fixture.StartAndSettle();
  const std::array<std::pair<Button, int>, 7> steps = {{
      {Button::kDown, 2},
      {Button::kDown, 3},
      {Button::kRight, 4},
      {Button::kDown, 1},
      {Button::kUp, 4},
      {Button::kLeft, 3},
      {Button::kUp, 2},
  }};
  for (const auto& [button, picture] : steps) {
    fixture.Press(button);
    fixture.Settle();
    EXPECT_EQ(fixture.viewer.Picture(), picture);
    EXPECT_TRUE(fixture.Shows(picture)) << picture;
  }
  for (const FakeDisplay::Call& call : ViewerFixture::Refreshes(fixture.NewCalls())) {
    EXPECT_EQ(call.mode, RefreshMode::kFast);
  }
  EXPECT_EQ(fixture.display.refused, 0);
}

TEST(PatternViewer, WritesAPictureThatIsNotReadyWhenItIsRequested) {
  ViewerFixture fixture;
  fixture.StartAndSettle();
  fixture.Press(Button::kUp);  // Picture 4: the one prepared ahead is 2.
  fixture.Settle();

  const std::vector<FakeDisplay::Call> calls = fixture.NewCalls();
  ASSERT_GE(calls.size(), 7u);
  ExpectSweep(std::span(calls).first(6), DisplayPlane::kNew);
  EXPECT_EQ(calls[6].op, Op::kRefresh);
  EXPECT_EQ(calls[6].mode, RefreshMode::kFast);
  EXPECT_TRUE(fixture.Shows(4));
}

TEST(PatternViewer, ShowsTheSamePictureAgainWithAHalfRefreshOnConfirmAndAFullOnBack) {
  ViewerFixture fixture;
  fixture.StartAndSettle();
  fixture.Press(Button::kConfirm);
  fixture.Settle();
  std::vector<FakeDisplay::Call> calls = fixture.NewCalls();
  ASSERT_GE(calls.size(), 13u);
  ExpectSweepOfBothPlanes(std::span(calls).first(12));
  EXPECT_EQ(calls[12].op, Op::kRefresh);
  EXPECT_EQ(calls[12].mode, RefreshMode::kHalf);
  EXPECT_EQ(fixture.viewer.Picture(), 1);
  EXPECT_TRUE(fixture.Shows(1));

  fixture.Press(Button::kBack);
  fixture.Settle();
  calls = ViewerFixture::Refreshes(fixture.NewCalls());
  ASSERT_EQ(calls.size(), 1u);
  EXPECT_EQ(calls[0].mode, RefreshMode::kFull);
  EXPECT_TRUE(fixture.Shows(1));
}

TEST(PatternViewer, AddsUpPressesMadeWhileThePanelIsBusyAndActsOnThemTogether) {
  ViewerFixture fixture;
  fixture.StartAndSettle();
  fixture.Press(Button::kDown);
  fixture.viewer.Tick();  // Picture 2's refresh, under way.
  fixture.Press(Button::kDown);
  fixture.Press(Button::kDown);
  fixture.viewer.Tick();
  EXPECT_EQ(fixture.viewer.Picture(), 2);
  fixture.Settle();

  EXPECT_EQ(fixture.viewer.Picture(), 4);
  EXPECT_TRUE(fixture.Shows(4));
  EXPECT_EQ(ViewerFixture::Refreshes(fixture.NewCalls()).size(), 2u);
}

TEST(PatternViewer, DoesNothingForPressesThatCancelOut) {
  ViewerFixture fixture;
  fixture.StartAndSettle();
  fixture.Press(Button::kDown);
  fixture.viewer.Tick();
  fixture.Press(Button::kDown);
  fixture.Press(Button::kUp);
  fixture.Settle();

  EXPECT_EQ(fixture.viewer.Picture(), 2);
  EXPECT_EQ(ViewerFixture::Refreshes(fixture.NewCalls()).size(), 1u);
}

TEST(PatternViewer, ShowsTheNewPictureWithTheRefreshOfARedrawRequestedWithAStep) {
  ViewerFixture fixture;
  fixture.StartAndSettle();
  fixture.Press(Button::kDown);
  fixture.viewer.Tick();
  fixture.Press(Button::kRight);
  fixture.Press(Button::kConfirm);
  fixture.Settle();

  EXPECT_EQ(fixture.viewer.Picture(), 3);
  EXPECT_TRUE(fixture.Shows(3));
  const std::vector<FakeDisplay::Call> refreshes = ViewerFixture::Refreshes(fixture.NewCalls());
  ASSERT_EQ(refreshes.size(), 2u);
  EXPECT_EQ(refreshes[1].mode, RefreshMode::kHalf);
}

TEST(PatternViewer, IgnoresEverythingButPressesOfTheSixButtonsItUses) {
  ViewerFixture fixture;
  fixture.StartAndSettle();
  fixture.Press(Button::kPower);
  fixture.viewer.OnInput({.timeUs = 0, .button = Button::kDown, .kind = InputEventKind::kRelease});
  fixture.Settle();
  EXPECT_TRUE(fixture.NewCalls().empty());
  EXPECT_EQ(fixture.viewer.Picture(), 1);
}

TEST(PatternViewer, SwitchesThePanelOffTwoSecondsAfterTheLastRefresh) {
  ViewerFixture fixture;
  fixture.StartAndSettle();
  fixture.Press(Button::kDown);
  fixture.Settle();
  EXPECT_TRUE(fixture.display.powered);

  fixture.clock.now += PatternViewer::kPowerOffAfterUs - 1;
  fixture.Settle();
  EXPECT_EQ(fixture.display.Count(Op::kPowerOff), 0u);
  EXPECT_TRUE(fixture.display.powered);

  fixture.clock.now += 1;
  fixture.Settle();
  EXPECT_EQ(fixture.display.Count(Op::kPowerOff), 1u);
  EXPECT_FALSE(fixture.display.powered);
  // And the picture after it is still ready for Down.
  fixture.NewCalls();
  fixture.Press(Button::kDown);
  fixture.viewer.Tick();
  const std::vector<FakeDisplay::Call> calls = fixture.NewCalls();
  ASSERT_EQ(calls.size(), 1u);
  EXPECT_EQ(calls[0].op, Op::kRefresh);
  EXPECT_TRUE(fixture.Shows(3));
}

TEST(PatternViewer, GoesToSleepWithItsVoltagesSwitchedOff) {
  ViewerFixture fixture;
  fixture.StartAndSettle();
  EXPECT_TRUE(fixture.display.powered);
  fixture.viewer.Sleep();
  fixture.Settle();

  EXPECT_EQ(fixture.viewer.CurrentState(), PatternViewer::State::kAsleep);
  EXPECT_EQ(fixture.display.Count(Op::kSleep), 1u);
  EXPECT_FALSE(fixture.display.powered);
  EXPECT_TRUE(fixture.Shows(1));
}

TEST(PatternViewer, LetsARefreshFinishBeforeGoingToSleep) {
  ViewerFixture fixture;
  fixture.StartAndSettle();
  fixture.Press(Button::kDown);
  fixture.viewer.Tick();  // The refresh, under way.
  fixture.viewer.Sleep();
  fixture.viewer.Tick();
  EXPECT_EQ(fixture.viewer.CurrentState(), PatternViewer::State::kReady);
  EXPECT_EQ(fixture.display.Count(Op::kSleep), 0u);

  fixture.Settle();
  EXPECT_EQ(fixture.viewer.CurrentState(), PatternViewer::State::kAsleep);
  EXPECT_TRUE(fixture.Shows(2));
}

TEST(PatternViewer, TurnsToTheNextPictureWhenAskedAsDownDoesButTracesNoPress) {
  bn::test::TraceFixture<64> trace;
  FakeDisplay display;
  display.present = true;
  bn::hw::PlanePanel panel(display, trace.clock);
  PatternViewer viewer(panel, trace.clock);
  viewer.Start();
  for (int turn = 0; turn < 4; ++turn) {
    display.busy = false;
    viewer.Tick();
  }
  std::array<bn::core::TraceRecord, 64> records{};
  (void)trace.tracer.Drain(records);

  trace.clock.now = 1'000'000;
  viewer.Turn();
  viewer.Tick();
  EXPECT_EQ(viewer.Picture(), 2);
  ASSERT_EQ(display.calls.back().op, Op::kRefresh);
  EXPECT_EQ(display.calls.back().mode, RefreshMode::kFast);
  EXPECT_EQ(trace.tracer.Drain(records), 0u);

  // Turns asked for while the panel is busy add up, as presses do.
  viewer.Turn();
  viewer.Turn();
  display.busy = false;
  viewer.Tick();
  EXPECT_EQ(viewer.Picture(), 4);
}

TEST(PatternViewer, ClosesWithAScreenAllBlackAfterTheRefreshInProgressAndThenSleeps) {
  ViewerFixture fixture;
  fixture.StartAndSettle();
  fixture.Press(Button::kDown);
  fixture.viewer.Tick();  // The refresh, under way.
  fixture.viewer.Close();
  fixture.viewer.Tick();
  EXPECT_EQ(fixture.viewer.CurrentState(), PatternViewer::State::kReady);
  EXPECT_FALSE(fixture.viewer.Idle());

  fixture.Settle();
  EXPECT_EQ(fixture.viewer.CurrentState(), PatternViewer::State::kAsleep);
  const std::vector<FakeDisplay::Call> refreshes = ViewerFixture::Refreshes(fixture.NewCalls());
  ASSERT_EQ(refreshes.size(), 2u);
  EXPECT_EQ(refreshes[0].mode, RefreshMode::kFast);
  EXPECT_EQ(refreshes[1].mode, RefreshMode::kFull);
  EXPECT_EQ(fixture.display.shown,
            std::vector<std::uint8_t>(fixture.display.size.RowBytes() * fixture.display.size.height, 0));
  EXPECT_EQ(fixture.display.Count(Op::kSleep), 1u);
  EXPECT_FALSE(fixture.display.powered);

  // Nothing more is shown.
  fixture.Press(Button::kDown);
  fixture.viewer.Turn();
  fixture.viewer.Close();
  fixture.Settle();
  EXPECT_TRUE(fixture.NewCalls().empty());
}

TEST(PatternViewer, ClosesOnlyWhenReady) {
  ViewerFixture fixture;
  fixture.viewer.Close();
  fixture.viewer.Turn();
  fixture.viewer.Tick();
  EXPECT_EQ(fixture.viewer.CurrentState(), PatternViewer::State::kNotStarted);
  EXPECT_TRUE(fixture.display.calls.empty());
}

TEST(PatternViewer, DropsPressesAfterASleepRequest) {
  ViewerFixture fixture;
  fixture.StartAndSettle();
  fixture.viewer.Sleep();
  fixture.Press(Button::kDown);
  fixture.Settle();
  EXPECT_EQ(fixture.viewer.CurrentState(), PatternViewer::State::kAsleep);
  EXPECT_EQ(fixture.viewer.Picture(), 1);
  EXPECT_EQ(ViewerFixture::Refreshes(fixture.NewCalls()).size(), 0u);
}

void ExpectTheRightPictureHoweverThePressesFallAroundASwitchOff(bn::hw::PlaneKeeping keeping) {
  struct Step {
    Button button;
    bool pauseAfter;
  };
  const std::array<Step, 20> steps = {{
      {Button::kDown, true},  {Button::kDown, true},   {Button::kDown, false}, {Button::kDown, true},
      {Button::kUp, true},    {Button::kUp, false},    {Button::kUp, false},   {Button::kDown, true},
      {Button::kDown, false}, {Button::kDown, false},  {Button::kDown, false}, {Button::kUp, true},
      {Button::kUp, true},    {Button::kRight, false}, {Button::kLeft, true},  {Button::kDown, true},
      {Button::kDown, true},  {Button::kDown, true},   {Button::kUp, false},   {Button::kUp, true},
  }};
  ViewerFixture fixture;
  fixture.display.keeping = keeping;
  fixture.StartAndSettle();
  fixture.Pause();  // Also with no step at all since the voltages came on.
  int expected = 1;
  for (std::size_t i = 0; i < steps.size(); ++i) {
    const bool forward = steps[i].button == Button::kDown || steps[i].button == Button::kRight;
    expected = forward ? (expected % 4) + 1 : ((expected + 2) % 4) + 1;
    fixture.Press(steps[i].button);
    fixture.Settle();
    ASSERT_EQ(fixture.viewer.Picture(), expected) << "step " << i;
    EXPECT_TRUE(fixture.Shows(expected)) << "step " << i;
    if (steps[i].pauseAfter) {
      fixture.Pause();
    }
  }
  EXPECT_EQ(fixture.viewer.CurrentState(), PatternViewer::State::kReady);
  EXPECT_EQ(fixture.display.refused, 0);
}

TEST(PatternViewer, ShowsTheRightPictureHoweverThePressesFallAroundASwitchOff) {
  ExpectTheRightPictureHoweverThePressesFallAroundASwitchOff(bn::hw::PlaneKeeping::kSwapping);
}

TEST(PatternViewer, ShowsTheRightPictureAroundSwitchOffsOnAPanelThatCopiesItsPlanes) {
  ExpectTheRightPictureHoweverThePressesFallAroundASwitchOff(bn::hw::PlaneKeeping::kCopying);
}

TEST(PatternViewer, ActsOnAPressMadeWhileTheVoltagesSwitchOffOnceTheyAreOff) {
  ViewerFixture fixture;
  fixture.StartAndSettle();
  fixture.Press(Button::kDown);
  fixture.Settle();
  fixture.clock.now += PatternViewer::kPowerOffAfterUs;
  fixture.viewer.Tick();  // Switching off, under way.
  ASSERT_TRUE(fixture.display.busy);
  fixture.Press(Button::kDown);
  fixture.Settle();

  EXPECT_EQ(fixture.viewer.Picture(), 3);
  EXPECT_TRUE(fixture.Shows(3));
  EXPECT_EQ(fixture.display.refused, 0);
}

TEST(PatternViewer, ReportsWhenItIsIdleAndHowLongARefreshTook) {
  ViewerFixture fixture;
  EXPECT_TRUE(fixture.viewer.Idle()) << "not started: there is nothing to do";
  fixture.viewer.Start();
  EXPECT_FALSE(fixture.viewer.Idle()) << "the viewer is preparing the first picture";
  fixture.viewer.Tick();
  ASSERT_TRUE(fixture.display.busy) << "the first picture's refresh is under way";
  EXPECT_FALSE(fixture.viewer.Idle());
  EXPECT_EQ(fixture.viewer.Refreshes(), 0u);

  // The panel finishes 1.2 s after the viewer requested the picture. The viewer
  // then still has the next picture to write ahead.
  fixture.clock.now += 1'200'000;
  fixture.FinishBusy();
  EXPECT_EQ(fixture.viewer.Refreshes(), 1u);
  EXPECT_EQ(fixture.viewer.LastRefreshUs(), 1'200'000u);
  EXPECT_FALSE(fixture.viewer.Idle());
  fixture.Settle();
  EXPECT_TRUE(fixture.viewer.Idle()) << "waiting only for the clock, to switch the voltages off";

  // A press counts as pending work until its refresh ends.
  fixture.Press(Button::kDown);
  EXPECT_FALSE(fixture.viewer.Idle());
  fixture.viewer.Tick();
  EXPECT_FALSE(fixture.viewer.Idle());
  fixture.clock.now += 420'000;
  fixture.FinishBusy();
  EXPECT_EQ(fixture.viewer.Refreshes(), 2u);
  EXPECT_EQ(fixture.viewer.LastRefreshUs(), 420'000u);
  fixture.Settle();
  EXPECT_TRUE(fixture.viewer.Idle());

  // Switching the voltages off is not a refresh.
  fixture.clock.now += PatternViewer::kPowerOffAfterUs;
  fixture.viewer.Tick();
  EXPECT_FALSE(fixture.viewer.Idle()) << "the panel is busy switching the voltages off";
  fixture.Settle();
  EXPECT_EQ(fixture.viewer.Refreshes(), 2u);
  EXPECT_TRUE(fixture.viewer.Idle());

  // Going to sleep counts as pending work until the panel is asleep, and after
  // that nothing ever does.
  fixture.viewer.Sleep();
  EXPECT_FALSE(fixture.viewer.Idle());
  fixture.viewer.Tick();
  EXPECT_EQ(fixture.viewer.CurrentState(), PatternViewer::State::kAsleep);
  EXPECT_TRUE(fixture.viewer.Idle());

  // A panel that could not be set up leaves nothing to do.
  ViewerFixture absent;
  absent.display.present = false;
  absent.viewer.Start();
  EXPECT_TRUE(absent.viewer.Idle());
}

TEST(PatternViewer, GivesUpOnAPanelThatNeverFinishes) {
  ViewerFixture fixture;
  fixture.viewer.Start();
  fixture.viewer.Tick();  // Writes its first picture and starts its refresh.
  fixture.clock.now += bn::hw::PlanePanel::kGiveUpUs;
  fixture.viewer.Tick();
  EXPECT_EQ(fixture.viewer.CurrentState(), PatternViewer::State::kReady);

  fixture.clock.now += 1;
  fixture.viewer.Tick();
  EXPECT_EQ(fixture.viewer.CurrentState(), PatternViewer::State::kFailed);

  // Even if the panel comes back, the viewer does nothing more.
  const std::size_t calls = fixture.display.calls.size();
  fixture.Press(Button::kDown);
  fixture.FinishBusy();
  EXPECT_EQ(fixture.display.calls.size(), calls);
}

TEST(PatternViewer, FailsIfThePanelRejectsAWrite) {
  // A picture that a press requests.
  ViewerFixture fixture;
  fixture.StartAndSettle();
  fixture.display.failWrites = true;
  fixture.Press(Button::kUp);
  fixture.viewer.Tick();  // Requested.
  fixture.viewer.Tick();  // Written, and rejected.
  EXPECT_EQ(fixture.viewer.CurrentState(), PatternViewer::State::kFailed);
  EXPECT_FALSE(fixture.Shows(4)) << "the picture never reached the panel";
  EXPECT_EQ(fixture.display.Count(Op::kRefresh), 1u);

  // The picture prepared ahead of time.
  ViewerFixture ahead;
  ahead.viewer.Start();
  ahead.display.failWrites = true;
  ahead.FinishBusy();
  EXPECT_EQ(ahead.viewer.CurrentState(), PatternViewer::State::kFailed);

  // The old-image plane, once the voltages are off after a fast refresh.
  ViewerFixture afterSwitchOff;
  afterSwitchOff.StartAndSettle();
  afterSwitchOff.Press(Button::kDown);
  afterSwitchOff.Settle();
  afterSwitchOff.clock.now += PatternViewer::kPowerOffAfterUs;
  afterSwitchOff.viewer.Tick();
  afterSwitchOff.display.failWrites = true;
  afterSwitchOff.FinishBusy();
  EXPECT_EQ(afterSwitchOff.viewer.CurrentState(), PatternViewer::State::kFailed);

  // The first picture.
  ViewerFixture atStart;
  atStart.display.failWrites = true;
  atStart.viewer.Start();
  atStart.viewer.Tick();
  EXPECT_EQ(atStart.viewer.CurrentState(), PatternViewer::State::kFailed);
  EXPECT_EQ(atStart.display.Count(Op::kRefresh), 0u);
}

TEST(PatternViewer, CoversAPanelOfAnotherShapeInWholeBands) {
  // 792 x 528: rows of 99 bytes, and a last band that is not a full one.
  ViewerFixture fixture;
  fixture.display.Resize({.width = 792, .height = 528});
  fixture.viewer.Start();
  fixture.viewer.Tick();

  std::size_t rowsToNew = 0;
  for (const FakeDisplay::Call& call : fixture.display.calls) {
    if (call.op == Op::kWrite && call.plane == DisplayPlane::kNew) {
      EXPECT_EQ(call.firstRow, rowsToNew);
      EXPECT_LE(call.rowCount, 80u);
      rowsToNew += call.rowCount;
    }
  }
  EXPECT_EQ(rowsToNew, 528u);
  EXPECT_EQ(fixture.display.shown, Picture(fixture.display, 1));
  EXPECT_EQ(fixture.display.refused, 0);
}

TEST(PatternViewer, TracesEachPressFromTheButtonToTheStartOfItsRefresh) {
  bn::test::TraceFixture<64> trace;
  FakeDisplay display;
  display.present = true;
  bn::hw::PlanePanel panel(display, trace.clock);
  PatternViewer viewer(panel, trace.clock);
  viewer.Start();
  for (int turn = 0; turn < 4; ++turn) {
    display.busy = false;
    viewer.Tick();
  }
  std::array<bn::core::TraceRecord, 64> records{};
  (void)trace.tracer.Drain(records);  // The first picture, and the second prepared ahead: no button was involved.

  // A press at 1.000 s, with nothing in the way, which the viewer acts on at
  // 1.006 s. The picture was ready, so there is no sweep.
  trace.clock.now = 1'000'000;
  viewer.OnInput({.timeUs = trace.clock.now, .button = Button::kDown, .kind = InputEventKind::kPress});
  trace.clock.now = 1'006'000;
  viewer.Tick();

  std::size_t count = trace.tracer.Drain(records);
  ASSERT_EQ(count, 1u);
  EXPECT_EQ(records[0].id, bn::reader::kSpanPressToRefresh);
  EXPECT_EQ(records[0].startUs, 1'000'000u);
  EXPECT_EQ(records[0].durationUs, 6'000u);
  EXPECT_EQ(records[0].arg, std::uint32_t{std::to_underlying(Button::kDown)});

  // Of several presses acted on together, the first is the one measured.
  trace.clock.now = 2'000'000;
  viewer.OnInput({.timeUs = 1'500'000, .button = Button::kRight, .kind = InputEventKind::kPress});
  viewer.OnInput({.timeUs = 1'700'000, .button = Button::kConfirm, .kind = InputEventKind::kPress});
  display.busy = false;
  viewer.Tick();  // Acts on the presses.
  viewer.Tick();  // Writes the picture and starts its refresh.
  count = trace.tracer.Drain(records);
  ASSERT_EQ(count, 2u);
  EXPECT_EQ(records[0].id, bn::hw::kSpanPicturePass);
  EXPECT_EQ(records[0].arg, 0u);
  EXPECT_EQ(records[1].id, bn::reader::kSpanPressToRefresh);
  EXPECT_EQ(records[1].startUs, 1'500'000u);
  EXPECT_EQ(records[1].arg, std::uint32_t{std::to_underlying(Button::kRight)});
}

}  // namespace
