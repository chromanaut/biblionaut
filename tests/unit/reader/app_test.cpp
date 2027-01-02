#include "app/app.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "app/device_check.h"
#include "app/screen_switcher.h"
#include "app/viewers.h"
#include "app_fixture.h"
#include "books/trace_ids.h"
#include "books/work_policy.h"
#include "core/endian.h"
#include "counters.h"
#include "crash_fakes.h"
#include "display_fakes.h"
#include "font_image.h"
#include "haptics_fakes.h"
#include "hw/plane_panel.h"
#include "hw/trace_ids.h"
#include "input_fakes.h"
#include "library/settings_screen.h"
#include "light_fakes.h"
#include "memory_fakes.h"
#include "power_fakes.h"
#include "reader/book_viewer.h"
#include "settings/version.h"
#include "storage_fakes.h"
#include "stream_fakes.h"
#include "trace_fakes.h"
#include "trials/controls_viewer.h"
#include "trials/drawing_viewer.h"
#include "ui/control_menu.h"
#include "ui/screen.h"
#include "ui/trace_ids.h"

namespace {

using bn::core::FrameType;
using bn::test::AppFixture;
using bn::test::StreamItem;

constexpr auto kStartId = std::to_underlying(bn::reader::kSpanAppStart);
constexpr auto kHeartbeatId = std::to_underlying(bn::reader::kInstantHeartbeat);
constexpr auto kPanelFailedId = std::to_underlying(bn::hw::kInstantPanelFailed);

// The calls that the application made to a test's own check or screen, and the
// answers that the application gets. A test declares this object before the
// application, which destroys the check or the screen.
struct Calls {
  int begins = 0;
  int starts = 0;
  int ticks = 0;
  int inputs = 0;
  // GCC requires a default value for every member that a designated initializer
  // leaves out. clang-tidy reports this one as redundant.
  std::vector<std::uint16_t> lightSwitches = {};  // NOLINT(readability-redundant-member-init)
  bool destroyed = false;
  // The check's answers: whether it is working, and whether it has work that it
  // can do at once.
  bool working = false;
  bool workWaiting = false;
  // How long after the last press the device should go to sleep, whether the
  // screen requests sleep, and how many times the application put the screen to
  // sleep.
  std::uint64_t sleepAfterUs = 0;
  bool sleepRequested = false;
  int sleeps = 0;
  // Whether the panel has shown something for a touch to act on.
  bool readyForTouch = true;
  bn::test::FakeClock* clock = nullptr;
  std::uint64_t tickUs = 0;
};

class CountingCheck final : public bn::reader::DeviceCheck {
 public:
  explicit CountingCheck(Calls& calls, bool withoutStorage = false) noexcept
      : calls_(calls), withoutStorage_(withoutStorage) {}
  CountingCheck(const CountingCheck&) = delete;
  CountingCheck& operator=(const CountingCheck&) = delete;
  ~CountingCheck() override { calls_.destroyed = true; }

  void Begin() noexcept override { ++calls_.begins; }
  void Tick() noexcept override {
    ++calls_.ticks;
    if (calls_.clock != nullptr) {
      calls_.clock->now += calls_.tickUs;
    }
  }
  bool Working() const noexcept override { return calls_.working; }
  bool WorkWaiting() const noexcept override { return calls_.workWaiting; }
  bool BeginsWithoutStorage() const noexcept override { return withoutStorage_; }
  void OnInput(const bn::core::InputEvent& /*event*/) noexcept override { ++calls_.inputs; }

 private:
  Calls& calls_;
  bool withoutStorage_;
};

class CountingScreen final : public bn::ui::Screen {
 public:
  explicit CountingScreen(Calls& calls, bool lightSleep = false) noexcept : calls_(calls), lightSleep_(lightSleep) {}
  CountingScreen(const CountingScreen&) = delete;
  CountingScreen& operator=(const CountingScreen&) = delete;
  ~CountingScreen() override { calls_.destroyed = true; }

  void Start() noexcept override { ++calls_.starts; }
  void LightSwitched(std::uint16_t level) noexcept override { calls_.lightSwitches.push_back(level); }
  void OnInput(const bn::core::InputEvent& /*event*/) noexcept override { ++calls_.inputs; }
  void Tick() noexcept override {
    ++calls_.ticks;
    if (calls_.clock != nullptr) {
      calls_.clock->now += calls_.tickUs;
    }
  }
  void Sleep() noexcept override { ++calls_.sleeps; }
  bool Resting() const noexcept override { return true; }
  bool WantsLightSleep() const noexcept override { return lightSleep_; }
  std::uint64_t SleepAfterUs() const noexcept override { return calls_.sleepAfterUs; }
  bool ReadyForTouch() const noexcept override { return calls_.readyForTouch; }
  bool TakeSleepRequest() noexcept override { return std::exchange(calls_.sleepRequested, false); }

 private:
  Calls& calls_;
  bool lightSleep_;
};

TEST(App, HasTheInputTakeTouchesOnceTheScreenHasShownSomethingToTouch) {
  Calls calls;  // Outlives the application, which destroys the screen.
  AppFixture fixture;
  calls.readyForTouch = false;
  ASSERT_TRUE(fixture.app.Show(new CountingScreen(calls)));
  fixture.app.Start();
  fixture.RunFor(100'000);
  EXPECT_GT(calls.ticks, 1);
  EXPECT_FALSE(fixture.input.takesTouches);
  // The buttons work from the start.
  fixture.input.Press(bn::core::Button::kDown, fixture.clock.now);
  fixture.RunFor(20'000);
  EXPECT_EQ(calls.inputs, 1);
  EXPECT_FALSE(fixture.input.takesTouches);

  calls.readyForTouch = true;
  fixture.RunFor(20'000);
  EXPECT_TRUE(fixture.input.takesTouches);
  // The application enables touches once. It does nothing when a screen later
  // shows something else.
  fixture.input.takesTouches = false;
  calls.readyForTouch = false;
  fixture.RunFor(20'000);
  calls.readyForTouch = true;
  fixture.RunFor(20'000);
  EXPECT_FALSE(fixture.input.takesTouches);
}

TEST(App, HasTheInputTakeTouchesForTheTestPatternFromItsFirstTurn) {
  AppFixture fixture;
  fixture.display.present = true;
  fixture.app.Start();
  EXPECT_FALSE(fixture.input.takesTouches);
  fixture.RunFor(20'000);
  EXPECT_TRUE(fixture.input.takesTouches);
}

TEST(App, DoesNothingBeforeStart) {
  AppFixture fixture;
  fixture.clock.now = 500;
  EXPECT_FALSE(fixture.app.Started());
  EXPECT_EQ(fixture.app.UptimeUs(), 0u);

  fixture.RunFor(10'000'000);
  EXPECT_TRUE(fixture.sink.received.empty());
  EXPECT_EQ(bn::core::ActiveTracer(), nullptr);
}

TEST(App, UptimeCountsFromStart) {
  AppFixture fixture;
  fixture.clock.now = 1'000;
  fixture.app.Start();
  EXPECT_TRUE(fixture.app.Started());
  EXPECT_EQ(fixture.app.UptimeUs(), 0u);

  fixture.clock.now = 3'500;
  EXPECT_EQ(fixture.app.UptimeUs(), 2'500u);
}

TEST(App, StartAnnouncesTheStreamWithItsVersion) {
  AppFixture fixture;
  fixture.app.Start();

  const auto hello = fixture.ItemsOfType(FrameType::kHello);
  ASSERT_EQ(hello.size(), 1u);
  ASSERT_FALSE(hello[0].payload.empty());
  EXPECT_EQ(hello[0].payload[0], bn::core::kStreamProtocolVersion);
  EXPECT_EQ(hello[0].Text(), bn::reader::Version());
  // The hello also gives the cause of the start, as the hardware reports it.
  ASSERT_GE(hello[0].payload.size(), 2u);
  EXPECT_EQ(hello[0].payload[1], std::to_underlying(bn::core::StartCause::kWatchdog));
}

TEST(App, SendsWhatTheHardwareReportsOfTheStartRightAfterTheHello) {
  // If the hardware reports nothing more, the application sends nothing more.
  AppFixture quiet;
  quiet.app.Start();
  for (const StreamItem& item : quiet.ItemsOfType(FrameType::kText)) {
    EXPECT_NE(item.Text().rfind("start: ", 0), 0u) << item.Text();
  }

  AppFixture fixture;
  bn::reader::App app{bn::reader::Services{.clock = fixture.clock,
                                           .traceSync = fixture.sync,
                                           .serial = fixture.sink,
                                           .memory = fixture.memory,
                                           .crash = fixture.crash,
                                           .display = fixture.panel,
                                           .input = fixture.input,
                                           .storage = fixture.storage,
                                           .fonts = fixture.fonts,
                                           .power = fixture.power,
                                           .startCause = bn::core::StartCause::kWatchdog,
                                           .startDetail = "chip reset 0x10: RTC watchdog; in light sleep",
                                           .heapPsramBytes = fixture.heapPsramBytes}};
  app.Start();
  std::vector<StreamItem> frames;
  for (StreamItem& item : fixture.Items()) {
    if (item.isFrame && item.type != FrameType::kTrace) {
      frames.push_back(std::move(item));
    }
  }
  ASSERT_GE(frames.size(), 2u);
  EXPECT_EQ(frames[0].type, FrameType::kHello);
  EXPECT_EQ(frames[1].type, FrameType::kText);
  EXPECT_EQ(frames[1].Text(), "start: chip reset 0x10: RTC watchdog; in light sleep");
}

TEST(App, SendsNoCrashFramesWhenNothingCrashed) {
  AppFixture fixture;
  fixture.app.Start();
  fixture.RunFor(2'000'000);
  EXPECT_TRUE(fixture.ItemsOfType(FrameType::kCrash).empty());
}

TEST(App, SetsTheVersionThatAnyCrashReportRecords) {
  AppFixture fixture;
  EXPECT_EQ(fixture.crash.version, nullptr);
  fixture.app.Start();
  EXPECT_STREQ(fixture.crash.version, bn::reader::Version());
}

TEST(App, SendsASavedCrashReportAfterTheHello) {
  AppFixture fixture;
  fixture.crash.report = bn::test::SampleCrashReport();
  fixture.crash.hasReport = true;
  fixture.app.Start();

  // The application sends the first pieces of the report when it starts, right
  // after the hello.
  const std::vector<StreamItem> atStart = fixture.Items();
  ASSERT_GE(atStart.size(), 2u);
  EXPECT_EQ(atStart[0].type, FrameType::kHello);
  EXPECT_EQ(atStart[1].type, FrameType::kCrash);
  // A full report is too much to send at once, so the next ticks send the rest.
  EXPECT_LT(fixture.CrashBytes().size(), bn::core::EncodedCrashReportSize(fixture.crash.report));

  fixture.RunFor(500'000);
  bn::core::CrashReport decoded{};
  ASSERT_TRUE(bn::core::DecodeCrashReport(fixture.CrashBytes(), decoded));
  EXPECT_EQ(bn::core::CrashText(decoded.reason), "Load access fault");
  EXPECT_EQ(decoded.bootsSince, 3u);

  // The application sends the report once per run.
  const std::size_t frames = fixture.ItemsOfType(FrameType::kCrash).size();
  fixture.RunFor(2'000'000);
  EXPECT_EQ(fixture.ItemsOfType(FrameType::kCrash).size(), frames);
}

TEST(App, KeepsTryingToSendACrashReportWhileTheSerialLineIsFull) {
  AppFixture fixture;
  fixture.crash.report = bn::test::SampleCrashReport();
  fixture.crash.hasReport = true;
  fixture.sink.full = true;
  fixture.app.Start();
  fixture.RunFor(1'000'000);
  EXPECT_TRUE(fixture.sink.received.empty());

  fixture.sink.full = false;
  fixture.RunFor(1'000'000);
  bn::core::CrashReport decoded{};
  ASSERT_TRUE(bn::core::DecodeCrashReport(fixture.CrashBytes(), decoded));
  EXPECT_EQ(decoded.stack, fixture.crash.report.stack);
}

TEST(App, FlushSendsTheRestOfACrashReport) {
  AppFixture fixture;
  fixture.crash.report = bn::test::SampleCrashReport();
  fixture.crash.hasReport = true;
  fixture.app.Start();
  fixture.app.Flush();

  bn::core::CrashReport decoded{};
  EXPECT_TRUE(bn::core::DecodeCrashReport(fixture.CrashBytes(), decoded));
}

TEST(App, ReportsAPanelThatCannotBeSetUpAndContinues) {
  AppFixture fixture;  // Its panel is absent.
  fixture.app.Start();
  EXPECT_EQ(fixture.app.Viewer().CurrentState(), bn::reader::PatternViewer::State::kFailed);
  fixture.input.Press(bn::core::Button::kDown, fixture.clock.now);
  fixture.RunFor(5'100'000);
  EXPECT_NE(fixture.Metrics().find("panel_ok=0["), std::string::npos) << fixture.Metrics();
  EXPECT_EQ(fixture.display.Count(bn::test::FakeDisplay::Op::kWrite), 0u);
}

TEST(App, PausesBeforeATurnOnlyWhenNoWorkIsWaiting) {
  // The test pattern alone has no work waiting.
  AppFixture plain;
  plain.display.present = true;
  plain.app.Start();
  EXPECT_EQ(plain.app.PauseUs(), bn::reader::App::kTurnPauseUs);
  plain.input.Press(bn::core::Button::kDown, plain.clock.now);
  EXPECT_EQ(plain.app.PauseUs(), 0U);
  EXPECT_TRUE(plain.input.Pending());
  plain.app.Tick();
  EXPECT_FALSE(plain.input.Pending());
  EXPECT_FALSE(plain.app.WorkWaiting());

  // The drawing viewer has drawings to draw. While it draws, the loop pauses
  // only as often as kLongestRunUs requires. After the viewer has drawn and
  // shown them, the loop pauses before each turn.
  AppFixture fixture;
  fixture.display.present = true;
  std::string body;
  for (int i = 0; i < 400; ++i) {
    body += "<circle cx='" + std::to_string(i % 40) + "' cy='" + std::to_string(i % 24) + "' r='3'/>";
  }
  const std::string drawing = "<svg xmlns='http://www.w3.org/2000/svg' width='40' height='24'>" + body + "</svg>";
  for (const char* name : {"/drawings/a.svg", "/drawings/b.svg"}) {
    fixture.storage.Put(name, {drawing.begin(), drawing.end()});
  }
  bn::reader::ViewDrawings(fixture.app, bn::reader::DrawingViewer::kFolder, true);
  fixture.app.Start();
  std::vector<std::uint64_t> pauses;
  std::uint64_t sinceAPause = 0;
  std::uint64_t longestRun = 0;
  for (int turn = 0; turn < 3000; ++turn) {
    const std::uint64_t pause = fixture.app.PauseUs();
    pauses.push_back(pause);
    sinceAPause = pause == 0 ? sinceAPause + 1000 : 0;
    longestRun = std::max(longestRun, sinceAPause);
    // Each turn takes a millisecond, and the panel finishes at once.
    fixture.clock.now += pause + 1000;
    fixture.display.busy = false;
    fixture.app.Tick();
  }
  EXPECT_GT(std::count(pauses.begin(), pauses.end(), 0U), 10);
  EXPECT_LE(longestRun, bn::reader::App::kLongestRunUs);
  // At the end, no work is waiting: the viewer has shown both drawings, and the
  // tour is over.
  EXPECT_FALSE(fixture.app.WorkWaiting());
  EXPECT_TRUE(std::all_of(pauses.end() - 50, pauses.end(),
                          [](std::uint64_t pause) { return pause == bn::reader::App::kTurnPauseUs; }));
}

TEST(WorkPolicy, CapsNestedWorkAndDistinguishesWaitingFromYielding) {
  using Policy = bn::reader::WorkPolicy;
  EXPECT_EQ(Policy::Foreground(100), 20'100U);
  EXPECT_EQ(Policy::Background(100), 5'100U);
  EXPECT_EQ(Policy::Background(18'000, Policy::Foreground(100)), 20'100U);
  EXPECT_EQ(Policy::Foreground(100, 90), 90U);
  EXPECT_EQ(Policy::Background(UINT64_MAX - 1), UINT64_MAX);
  EXPECT_EQ(Policy::NextPause(true, Policy::kLongestRunUs - 1), Policy::Pause::kNone);
  EXPECT_EQ(Policy::NextPause(true, Policy::kLongestRunUs), Policy::Pause::kYield);
  EXPECT_EQ(Policy::NextPause(false, Policy::kLongestRunUs), Policy::Pause::kWait);
}

TEST(App, PausesOnlyNowAndThenWhileACheckHasWorkThatItCanDoAtOnce) {
  constexpr std::uint64_t kSliceUs = 20'000;
  // The second check works a slice each turn. The first has nothing to do.
  Calls idle;
  Calls busy;
  AppFixture fixture;
  fixture.display.present = true;
  busy.working = true;
  busy.workWaiting = true;
  busy.clock = &fixture.clock;
  busy.tickUs = kSliceUs;
  ASSERT_TRUE(fixture.app.Add(new CountingCheck(idle)));
  ASSERT_TRUE(fixture.app.Add(new CountingCheck(busy)));
  EXPECT_FALSE(fixture.app.WorkWaiting()) << "no check has begun before the start";
  fixture.app.Start();
  EXPECT_TRUE(fixture.app.WorkWaiting());

  const auto yields = bn::test::CounterNow("turn_yields");
  constexpr int kTurns = 200;
  int pauses = 0;
  std::uint64_t sinceAPause = 0;
  std::uint64_t longestRun = 0;
  for (int turn = 0; turn < kTurns; ++turn) {
    if (const std::uint64_t pause = fixture.app.PauseUs(); pause != 0) {
      EXPECT_EQ(pause, bn::reader::App::kTurnPauseUs);
      fixture.clock.now += pause;
      ++pauses;
      sinceAPause = 0;
    }
    fixture.app.Tick();
    sinceAPause += kSliceUs;
    longestRun = std::max(longestRun, sinceAPause);
  }
  EXPECT_EQ(busy.ticks, kTurns);
  // The loop still pauses often enough for the device's idle task, which the
  // watchdog monitors. A turn that begins within the limit may end past it.
  EXPECT_GE(pauses, 2);
  EXPECT_LE(longestRun, bn::reader::App::kLongestRunUs + kSliceUs);
  // The pauses take little of the run. One pause for each slice would take a
  // third of it.
  EXPECT_LT(static_cast<std::uint64_t>(pauses) * bn::reader::App::kTurnPauseUs, kTurns * kSliceUs / 20);

  // While the check waits for something, it is still working, and the loop
  // pauses before every turn.
  busy.workWaiting = false;
  busy.tickUs = 0;
  EXPECT_FALSE(fixture.app.WorkWaiting());
  EXPECT_FALSE(fixture.app.Idle());
  for (int turn = 0; turn < 10; ++turn) {
    EXPECT_EQ(fixture.app.PauseUs(), bn::reader::App::kTurnPauseUs);
    fixture.app.Tick();
  }
  EXPECT_EQ(bn::test::CounterNow("turn_yields") - yields, static_cast<std::uint32_t>(pauses));
}

TEST(App, DrawsWithTheFontsImageInPlaceOfTheTestPattern) {
  // Each character of this face is a block with two thirds of full ink.
  bn::test::ImageFace face = bn::test::EmptyFace(0, 0, 20);
  for (std::uint32_t letter = '!'; letter <= '~'; ++letter) {
    face.glyphs[letter] = bn::test::Block(40, 8, 10, 2);
  }
  face.glyphs[' '] = bn::test::Blank(20);
  face.glyphs[0x2039] = bn::test::Block(40, 8, 10, 2);  // The arrow of Back.
  const std::vector<std::uint8_t> image = bn::test::FontImageBytes({face});
  AppFixture fixture;
  fixture.fonts = bn::core::MemoryByteMap(image);
  fixture.display.present = true;
  fixture.display.levels = 4;
  fixture.display.Resize({.width = 600, .height = 600});
  const bn::reader::ControlsViewer* const controlsViewer = bn::reader::ViewControls(fixture.app);
  ASSERT_NE(controlsViewer, nullptr);
  fixture.app.Start();
  // The loop does not pause while the viewer writes the page to the panel. The
  // refresh, which ends at once here, and the gray pass follow.
  EXPECT_TRUE(fixture.app.WorkWaiting());
  EXPECT_EQ(fixture.app.PauseUs(), 0U);
  for (int turn = 0; turn < 200; ++turn) {
    fixture.clock.now += 1000;
    fixture.display.busy = false;
    fixture.app.Tick();
  }
  EXPECT_EQ(controlsViewer->Shown(), 1U);
  EXPECT_EQ(fixture.display.Count(bn::test::FakeDisplay::Op::kRefresh), 1U);
  EXPECT_EQ(fixture.display.Count(bn::test::FakeDisplay::Op::kGrayRefresh), 1U);
  EXPECT_FALSE(fixture.app.WorkWaiting());
  EXPECT_EQ(fixture.app.PauseUs(), bn::reader::App::kTurnPauseUs);
  // The first character is dark gray, and the corner of the page is white.
  ASSERT_FALSE(controlsViewer->Glyphs().empty());
  const bn::ui::GlyphPanel::Placed& first = controlsViewer->Glyphs().front();
  EXPECT_EQ(first.kind, bn::ui::GlyphPanel::Placed::Kind::kGlyph);
  EXPECT_EQ(fixture.display.LevelAt(static_cast<std::size_t>(first.x), static_cast<std::size_t>(first.y)), 1);
  EXPECT_EQ(fixture.display.LevelAt(2, 2), 3);
}

TEST(App, ShowsTheTestPatternAndLetsTheButtonsStepThroughIt) {
  AppFixture fixture;
  fixture.display.present = true;
  fixture.app.Start();
  EXPECT_TRUE(fixture.input.started);
  EXPECT_EQ(fixture.app.Viewer().Picture(), 1);
  fixture.RunFor(100'000);  // Writes the first picture and starts its refresh.
  EXPECT_EQ(fixture.display.Count(bn::test::FakeDisplay::Op::kRefresh), 1u);
  fixture.display.busy = false;
  fixture.RunFor(100'000);

  // Press Down, and release it, which changes nothing.
  fixture.input.Press(bn::core::Button::kDown, fixture.clock.now);
  fixture.input.Release(bn::core::Button::kDown, fixture.clock.now + 80'000);
  fixture.RunFor(100'000);
  EXPECT_EQ(fixture.app.Viewer().Picture(), 2);
  EXPECT_EQ(fixture.display.Count(bn::test::FakeDisplay::Op::kRefresh), 2u);
  EXPECT_TRUE(fixture.input.events.empty());

  fixture.display.busy = false;
  fixture.RunFor(5'100'000);
  const std::string metrics = fixture.Metrics();
  EXPECT_NE(metrics.find("panel_ok=1["), std::string::npos) << metrics;
  EXPECT_NE(metrics.find("panel_picture=2["), std::string::npos) << metrics;
  EXPECT_NE(metrics.find("input_ok=1["), std::string::npos) << metrics;
  EXPECT_NE(metrics.find("button_presses="), std::string::npos) << metrics;

  // The trace has the press, from the button to the refresh.
  int presses = 0;
  int passes = 0;
  for (const auto& [id, arg] : fixture.TraceRecords()) {
    presses += id == std::to_underlying(bn::ui::kSpanPressToRefresh) ? 1 : 0;
    passes += id == std::to_underlying(bn::hw::kSpanPicturePass) ? 1 : 0;
  }
  EXPECT_EQ(presses, 1);
  // The viewer writes the first picture, the second ahead of the press, and the
  // third after the press.
  EXPECT_EQ(passes, 3);
}

TEST(App, TimesQueuedButtonPressesAndHoldsOnlyAtLevelThree) {
  AppFixture fixture;
  fixture.app.Start();
  fixture.input.PressAndHold(bn::core::Button::kDown, fixture.clock.now);
  fixture.clock.now += bn::core::kHoldUs + 1'000;
  fixture.app.Tick();
  fixture.app.Flush();
  int presses = 0;
  int holds = 0;
  for (const auto& [id, arg] : fixture.TraceRecords()) {
    if (id == std::to_underlying(bn::reader::kSpanPressToDispatch)) {
      ++presses;
      EXPECT_EQ(arg, std::to_underlying(bn::core::Button::kDown));
    }
    if (id == std::to_underlying(bn::reader::kSpanHoldToDispatch)) {
      ++holds;
    }
  }
  EXPECT_EQ(presses, BN_TRACE_LEVEL >= 3 ? 1 : 0);
  EXPECT_EQ(holds, BN_TRACE_LEVEL >= 3 ? 1 : 0);
}

TEST(App, StepsThroughTheTestPatternAtATouchAsAtTheButtonItStandsFor) {
  AppFixture fixture;
  fixture.display.present = true;
  fixture.app.Start();
  fixture.RunFor(100'000);
  fixture.display.busy = false;
  fixture.RunFor(100'000);
  // A touch in the middle of the page acts as Down, which shows the next
  // picture. The finger's moves and its lift do nothing.
  fixture.input.Touch(500, 500, fixture.clock.now);
  fixture.input.Move(100, 500, fixture.clock.now);
  fixture.input.Lift(500, 500, fixture.clock.now);
  fixture.RunFor(100'000);
  EXPECT_EQ(fixture.app.Viewer().Picture(), 2);
  fixture.display.busy = false;
  fixture.RunFor(100'000);
  // A touch on the left third acts as Up, which shows the previous picture.
  fixture.input.Touch(100, 500, fixture.clock.now);
  fixture.RunFor(100'000);
  EXPECT_EQ(fixture.app.Viewer().Picture(), 1);
  EXPECT_TRUE(fixture.input.events.empty());
}

TEST(App, ThePanelsPlanesCanBeCheckedAsItRuns) {
  AppFixture fixture;
  fixture.display.present = true;
  fixture.panel.CheckPlanes();
  fixture.app.Start();
  fixture.RunFor(100'000);
  fixture.display.busy = false;
  fixture.RunFor(1'000'000);
  EXPECT_GT(fixture.display.reads, 0);
  fixture.RunFor(5'000'000);
  EXPECT_NE(fixture.Metrics().find("plane_checks="), std::string::npos) << fixture.Metrics();
  EXPECT_NE(fixture.Metrics().find("planes_unexpected="), std::string::npos) << fixture.Metrics();

  // Without CheckPlanes(), nothing reads the panel.
  AppFixture plain;
  plain.display.present = true;
  plain.app.Start();
  plain.RunFor(100'000);
  plain.display.busy = false;
  plain.RunFor(1'000'000);
  EXPECT_EQ(plain.display.reads, 0);
}

TEST(App, StartsStorageAndReportsWhetherItStarted) {
  AppFixture fixture;
  fixture.app.Start();
  EXPECT_TRUE(fixture.storage.started);
  fixture.RunFor(5'100'000);
  EXPECT_NE(fixture.Metrics().find("storage_ok=1["), std::string::npos) << fixture.Metrics();
  bool traced = false;
  for (const auto& [id, arg] : fixture.TraceRecords()) {
    traced = traced || (id == std::to_underlying(bn::reader::kSpanStorageStart) && arg == 0);
  }
  EXPECT_TRUE(traced);
  // The application itself changes nothing on the card.
  EXPECT_EQ(fixture.storage.changes, 0);

  AppFixture noCard;
  noCard.storage.present = false;
  noCard.app.Start();
  noCard.RunFor(5'100'000);
  EXPECT_NE(noCard.Metrics().find("storage_ok=0["), std::string::npos) << noCard.Metrics();
}

TEST(App, ABezelHoldTogglesTheLightAndATapLeavesItAlone) {
  using enum bn::core::InputEventKind;
  bn::test::FakeLight light;
  light.level = 317;
  Calls calls;
  AppFixture fixture(light);
  ASSERT_TRUE(fixture.app.Show(new CountingScreen(calls)));
  fixture.power.canSleep = true;
  fixture.app.Start();
  fixture.input.events.push_back({.kind = kBezelTap});
  fixture.app.Tick();
  EXPECT_TRUE(light.sets.empty());
  fixture.input.events.push_back({.kind = kBezelHold});
  fixture.app.Tick();
  EXPECT_EQ(light.level, 0);
  fixture.input.events.push_back({.kind = kBezelHold});
  fixture.app.Tick();
  EXPECT_EQ(light.sets, (std::vector<std::uint16_t>{0, 317}));
  EXPECT_EQ(calls.lightSwitches, (std::vector<std::uint16_t>{0, 317}));
  EXPECT_FALSE(fixture.app.Asleep());
}

TEST(App, TwoShortPowerPressesLeaveTheLightAloneAndAHoldStillSleeps) {
  using enum bn::core::Button;
  bn::test::FakeLight light;
  AppFixture fixture(light);
  fixture.power.canSleep = true;
  fixture.app.Start();
  fixture.input.Press(kPower, 0);
  fixture.input.Release(kPower, 50'000);
  fixture.input.Press(kPower, 100'000);
  fixture.input.Release(kPower, 150'000);
  fixture.RunFor(200'000);
  EXPECT_TRUE(light.sets.empty());
  EXPECT_FALSE(fixture.app.Asleep());
  fixture.input.PressAndHold(kPower, 300'000);
  fixture.input.Release(kPower, 950'000);
  fixture.RunFor(1'000'000);
  EXPECT_TRUE(light.sets.empty());
  EXPECT_TRUE(fixture.app.Asleep());
}

TEST(App, PutsTheDeviceToSleepWhenPowerIsHeldAndNotWhenItIsPressed) {
  using Op = bn::test::FakeDisplay::Op;
  bn::test::FakeHaptics motor;
  AppFixture fixture(motor);
  fixture.display.present = true;
  fixture.power.canSleep = true;
  fixture.app.Start();
  fixture.RunFor(100'000);
  fixture.display.busy = false;
  fixture.RunFor(100'000);

  // A press that ends before it counts as a hold, as when something bumps the
  // button.
  fixture.input.Press(bn::core::Button::kPower, fixture.clock.now);
  fixture.input.Release(bn::core::Button::kPower, fixture.clock.now + 100'000);
  fixture.RunFor(200'000);
  EXPECT_EQ(fixture.display.Count(Op::kPowerOff), 0u);
  EXPECT_EQ(fixture.power.sleeps, 0);
  EXPECT_FALSE(fixture.app.Asleep());
  EXPECT_TRUE(motor.on);

  fixture.input.PressAndHold(bn::core::Button::kPower, fixture.clock.now);
  fixture.RunFor(50'000);
  EXPECT_FALSE(motor.on) << "touches must stop buzzing as the panel goes to sleep";
  // The panel's voltages are still on after the first picture, so the
  // application turns them off first.
  EXPECT_EQ(fixture.display.Count(Op::kPowerOff), 1u);
  EXPECT_EQ(fixture.power.sleeps, 0);
  EXPECT_FALSE(fixture.app.Asleep());
  EXPECT_FALSE(fixture.app.Idle()) << "going to sleep is pending work";

  fixture.display.busy = false;
  fixture.RunFor(50'000);
  EXPECT_EQ(fixture.display.Count(Op::kSleep), 1u);
  EXPECT_EQ(fixture.app.Viewer().CurrentState(), bn::reader::PatternViewer::State::kAsleep);
  EXPECT_EQ(fixture.power.sleeps, 1);
  EXPECT_EQ(fixture.power.confirmations, 0);
  EXPECT_TRUE(fixture.app.Asleep());
  EXPECT_TRUE(fixture.app.Idle());
  EXPECT_FALSE(motor.on);
  // The application sent the trace before it slept. The trace has the time from
  // the press to sleep.
  int traced = 0;
  for (const auto& [id, arg] : fixture.TraceRecords()) {
    traced += id == std::to_underlying(bn::reader::kSpanPressToSleep) ? 1 : 0;
  }
  EXPECT_EQ(traced, 1);

  // The application does nothing more after that.
  const std::size_t sent = fixture.sink.received.size();
  const std::size_t calls = fixture.display.calls.size();
  fixture.input.Press(bn::core::Button::kDown, fixture.clock.now);
  fixture.input.PressAndHold(bn::core::Button::kPower, fixture.clock.now);
  fixture.RunFor(6'000'000);
  EXPECT_EQ(fixture.sink.received.size(), sent);
  EXPECT_EQ(fixture.display.calls.size(), calls);
  EXPECT_EQ(fixture.power.sleeps, 1);
}

TEST(App, LetsTheRefreshInProgressFinishBeforeSleeping) {
  AppFixture fixture;
  fixture.display.present = true;
  fixture.power.canSleep = true;
  fixture.app.Start();
  fixture.input.PressAndHold(bn::core::Button::kPower, fixture.clock.now);
  fixture.RunFor(1'000'000);
  EXPECT_EQ(fixture.power.sleeps, 0) << "the viewer is still preparing the first picture";

  fixture.display.busy = false;
  fixture.RunFor(50'000);
  fixture.display.busy = false;
  fixture.RunFor(50'000);
  EXPECT_EQ(fixture.power.sleeps, 1);
  EXPECT_EQ(fixture.display.refused, 0);
}

TEST(App, StaysAwakeWhereTheDeviceCannotSleep) {
  AppFixture fixture;
  fixture.display.present = true;
  fixture.app.Start();
  fixture.RunFor(100'000);
  fixture.display.busy = false;
  fixture.RunFor(100'000);

  fixture.input.PressAndHold(bn::core::Button::kPower, fixture.clock.now);
  fixture.RunFor(100'000);
  EXPECT_EQ(fixture.display.Count(bn::test::FakeDisplay::Op::kSleep), 0u);
  EXPECT_FALSE(fixture.app.Asleep());
  fixture.input.Press(bn::core::Button::kDown, fixture.clock.now);
  fixture.RunFor(100'000);
  EXPECT_EQ(fixture.app.Viewer().Picture(), 2);
}

// In these tests, the book viewer has no panel, so it fails at its start and
// then waits for nothing (BookViewer::Idle()). Whether the application is idle
// then depends on the application alone.

TEST(App, AsksTheDeviceToSleepLightlyWhileTheBookViewerWaits) {
  AppFixture fixture;
  ASSERT_NE(bn::reader::ViewBook(fixture.app), nullptr);
  fixture.app.Start();
  EXPECT_EQ(fixture.power.modesAsked, std::vector<bn::core::PowerMode>{bn::core::PowerMode::kLightSleep});
  EXPECT_TRUE(fixture.app.SleepsLightly());
  EXPECT_EQ(fixture.power.starts, 1) << "the port reads USB power once it has started";
  EXPECT_EQ(fixture.Texts("power: "),
            std::vector<std::string>{"power: the device sleeps lightly while the book viewer waits for a press, "
                                     "except on USB power and in the first minute"});
}

TEST(App, PassesTheDeviceProbeToTheBookViewerForProfiling) {
  const auto image = bn::test::FontImageBytes({bn::test::EmptyFace(0, 0, 20)});
  AppFixture fixture;
  fixture.fonts = bn::core::MemoryByteMap(image);
  fixture.display.present = true;
  fixture.display.Resize({.width = 240, .height = 400});
  fixture.memory.psram = bn::core::HeapStats{.freeBytes = 90000, .largestFreeBlock = 50000, .lowestFreeBytes = 40000};
  ASSERT_NE(bn::reader::ViewBook(fixture.app), nullptr);
  fixture.app.Start();
  const auto lines = fixture.Texts("book: memory ");
  if (BN_TRACE_LEVEL >= 3) {
    ASSERT_GE(lines.size(), 2U);
    EXPECT_EQ(lines.front(), "book: memory before_allocate psram free=90000 largest=50000 low=40000");
    EXPECT_EQ(lines.at(1), "book: memory allocated psram free=90000 largest=50000 low=40000");
  } else {
    EXPECT_TRUE(lines.empty());
  }
}

TEST(App, NamesTheDeviceInTheSettingsAboutListAndKeepsItsSerialNumberOutOfTheStream) {
  const auto image = bn::test::FontImageBytes({bn::test::EmptyFace(0, 0, 20)});
  AppFixture fixture(0, true);
  fixture.fonts = bn::core::MemoryByteMap(image);
  fixture.display.present = true;
  fixture.display.Resize({.width = 240, .height = 400});
  const bn::reader::ScreenSwitcher* const switcher = bn::reader::ViewBookSwitcher(fixture.app, false, {}, {}, true, {});
  ASSERT_NE(switcher, nullptr);
  fixture.app.Start();
  // The card has no books, so the application starts in the library. Settings is
  // the tab at its right, and About the row under Sleep screen.
  const auto settle = [&fixture] {
    for (int turn = 0; turn < 200; ++turn) {
      fixture.display.busy = false;
      fixture.RunFor(1000, 1000);
    }
  };
  settle();
  for (const auto button : {bn::core::Button::kRight, bn::core::Button::kDown, bn::core::Button::kConfirm}) {
    fixture.input.events.push_back({.button = button, .kind = bn::core::InputEventKind::kPress});
    settle();
  }
  ASSERT_NE(switcher->Settings(), nullptr);
  const bn::ui::ControlMenu& about = switcher->Settings()->Menu();
  ASSERT_EQ(about.Title(), "About");
  EXPECT_EQ(about.TextAt(2).second, AppFixture::kDeviceName);
  EXPECT_EQ(about.TextAt(3).second, AppFixture::kSerialNumber);
  EXPECT_EQ(about.TextAt(4).second, "20 pixels");
  const std::string sent(fixture.sink.received.begin(), fixture.sink.received.end());
  EXPECT_FALSE(sent.empty());
  EXPECT_FALSE(sent.contains(AppFixture::kSerialNumber));
}

TEST(App, KeepsTheDeviceAwakeOnUsbPowerAndInTheFirstMinute) {
  AppFixture fixture;
  fixture.power.external = false;
  ASSERT_NE(bn::reader::ViewBook(fixture.app), nullptr);
  fixture.app.Start();
  fixture.RunFor(bn::reader::App::kAwakeAtStartUs - 100'000);
  EXPECT_FALSE(fixture.app.Idle()) << "the first minute";
  fixture.RunFor(200'000);
  EXPECT_TRUE(fixture.app.Idle());

  fixture.power.external = true;
  fixture.RunFor(50'000);
  EXPECT_FALSE(fixture.app.Idle()) << "USB power";
  fixture.power.external = false;
  fixture.RunFor(50'000);
  EXPECT_TRUE(fixture.app.Idle());
}

TEST(App, LeavesTheDeviceAwakeWhereItsPortCannotSleepLightly) {
  AppFixture fixture;
  fixture.power.external = false;
  fixture.power.modesWork = false;
  ASSERT_NE(bn::reader::ViewBook(fixture.app), nullptr);
  fixture.app.Start();
  EXPECT_FALSE(fixture.app.SleepsLightly());
  EXPECT_EQ(fixture.power.starts, 0) << "nothing needs the port";
  fixture.RunFor(bn::reader::App::kSleepLogIntervalUs + 1'000'000);
  EXPECT_EQ(fixture.Texts("power: "),
            std::vector<std::string>{"power: the device stays awake while the book viewer waits for a press"});
}

TEST(App, LogsTheLightSleepDoneEachMinute) {
  AppFixture fixture;
  ASSERT_NE(bn::reader::ViewBook(fixture.app), nullptr);
  fixture.app.Start();
  fixture.power.sleeping = {.asleepUs = 45'500'000, .sleeps = 1500};
  fixture.RunFor(bn::reader::App::kSleepLogIntervalUs);
  fixture.power.sleeping = {.asleepUs = 46'600'000, .sleeps = 1501};
  fixture.RunFor(bn::reader::App::kSleepLogIntervalUs);
  // In a minute without sleep, as on USB power, the application logs nothing.
  fixture.RunFor(bn::reader::App::kSleepLogIntervalUs);
  const std::vector<std::string> lines = fixture.Texts("power: asleep");
  EXPECT_EQ(lines, (std::vector<std::string>{"power: asleep 45 s of the last 60 s, in 1500 light sleeps",
                                             "power: asleep 1 s of the last 60 s, in 1 light sleep"}));
}

TEST(App, AsksTheTestPatternsDeviceForNoPowerMode) {
  AppFixture fixture;
  fixture.power.external = false;
  fixture.app.Start();
  fixture.RunFor(bn::reader::App::kAwakeAtStartUs + 1'000'000);
  EXPECT_TRUE(fixture.power.modesAsked.empty());
  EXPECT_FALSE(fixture.app.SleepsLightly());
  EXPECT_TRUE(fixture.Texts("power: ").empty());
}

TEST(App, PutsTheDeviceToSleepOnceNobodyHasUsedItForAsLongAsTheScreenSays) {
  Calls calls;
  calls.sleepAfterUs = 10'000'000;
  bn::test::FakeHaptics motor;
  AppFixture fixture(motor);
  fixture.power.canSleep = true;
  fixture.power.external = false;
  ASSERT_TRUE(fixture.app.Show(new CountingScreen(calls)));
  fixture.app.Start();
  fixture.RunFor(9'000'000);
  EXPECT_EQ(calls.sleeps, 0);

  // A press starts the count again, and so does a touch.
  fixture.input.Press(bn::core::Button::kDown, fixture.clock.now);
  fixture.RunFor(9'000'000);
  EXPECT_EQ(calls.sleeps, 0);
  fixture.input.Touch(500, 500, fixture.clock.now);
  fixture.RunFor(9'000'000);
  EXPECT_EQ(calls.sleeps, 0);
  EXPECT_FALSE(fixture.app.Asleep());
  EXPECT_TRUE(motor.on);

  fixture.RunFor(1'500'000);
  EXPECT_EQ(calls.sleeps, 1) << "the screen is put to sleep first, as when Power is held";
  EXPECT_EQ(fixture.power.sleeps, 1);
  EXPECT_TRUE(fixture.app.Asleep());
  EXPECT_FALSE(motor.on);
  EXPECT_EQ(fixture.Texts("power: "),
            std::vector<std::string>{"power: no press or touch for 10 s, so the device goes to sleep"});
}

TEST(App, DoesNotPutTheDeviceToSleepByItselfOnUsbPower) {
  Calls calls;
  calls.sleepAfterUs = 10'000'000;
  AppFixture fixture;
  fixture.power.canSleep = true;
  fixture.power.external = true;
  ASSERT_TRUE(fixture.app.Show(new CountingScreen(calls)));
  fixture.app.Start();
  EXPECT_EQ(fixture.power.starts, 0);
  fixture.RunFor(30'000'000);
  EXPECT_EQ(fixture.power.starts, 1) << "the port reads USB power once it has started";
  EXPECT_EQ(fixture.power.confirmations, 0);
  EXPECT_FALSE(fixture.app.Asleep());

  // The count begins when USB power goes, and not at the last press.
  fixture.power.external = false;
  fixture.RunFor(9'000'000);
  EXPECT_FALSE(fixture.app.Asleep());
  fixture.RunFor(1'500'000);
  EXPECT_TRUE(fixture.app.Asleep());
}

TEST(App, WaitsAnotherIntervalIfBatteryPowerCannotBeConfirmed) {
  Calls calls;
  calls.sleepAfterUs = 10'000'000;
  AppFixture fixture;
  fixture.power.canSleep = true;
  fixture.power.external = false;
  fixture.power.batteryConfirmed = false;
  ASSERT_TRUE(fixture.app.Show(new CountingScreen(calls)));
  fixture.app.Start();
  fixture.RunFor(9'000'000);
  EXPECT_EQ(fixture.power.confirmations, 0);
  fixture.RunFor(1'000'000);
  EXPECT_EQ(fixture.power.confirmations, 1);
  EXPECT_EQ(calls.sleeps, 0);
  EXPECT_TRUE(fixture.Texts("power: ").empty());

  fixture.power.batteryConfirmed = true;
  fixture.RunFor(9'000'000);
  EXPECT_EQ(fixture.power.confirmations, 1);
  EXPECT_FALSE(fixture.app.Asleep());
  fixture.RunFor(1'000'000);
  EXPECT_EQ(fixture.power.confirmations, 2);
  EXPECT_EQ(calls.sleeps, 1);
  EXPECT_TRUE(fixture.app.Asleep());
}

TEST(App, SwitchesTheDeviceOffOnceItsBatteryHasReadTooLowThreeTimes) {
  Calls calls;
  AppFixture fixture;
  fixture.power.external = false;
  fixture.power.switchOffUnderMv = 3400;
  fixture.power.battery.millivolts = 3399;
  ASSERT_TRUE(fixture.app.Show(new CountingScreen(calls)));
  fixture.app.Start();
  fixture.RunFor(119'000'000);
  EXPECT_EQ(calls.sleeps, 0) << "two readings so far, at the start and a minute later";

  // A reading at the limit starts the count again.
  fixture.power.battery.millivolts = 3400;
  fixture.RunFor(60'000'000);
  fixture.power.battery.millivolts = 3390;
  fixture.RunFor(120'000'000);
  EXPECT_EQ(calls.sleeps, 0);
  EXPECT_EQ(fixture.power.switchedOff, 0);

  fixture.RunFor(60'000'000);
  EXPECT_EQ(calls.sleeps, 1) << "the screen is put to sleep first, as when Power is held";
  EXPECT_EQ(fixture.power.switchedOff, 1);
  EXPECT_TRUE(fixture.app.Asleep());
  EXPECT_EQ(fixture.Texts("power: "),
            std::vector<std::string>{"power: the battery has read under 3400 mV 3 times in a row, now 3390 mV, so "
                                     "the device switches off"});
}

TEST(App, RetriesAFailedPowerStartAtTheNextVoltageReading) {
  Calls calls;
  calls.sleepAfterUs = 600'000'000;
  AppFixture fixture;
  fixture.power.present = false;
  fixture.power.canSleep = true;
  fixture.power.external = false;
  fixture.power.switchOffUnderMv = 3400;
  fixture.power.battery.millivolts = 3300;
  ASSERT_TRUE(fixture.app.Show(new CountingScreen(calls)));
  fixture.app.Start();
  fixture.RunFor(1'000'000);
  fixture.power.present = true;
  fixture.RunFor(58'000'000);
  EXPECT_EQ(fixture.power.starts, 1);
  EXPECT_EQ(fixture.power.batteryReads, 0);
  fixture.RunFor(120'000'000);
  EXPECT_EQ(fixture.power.starts, 2);
  EXPECT_EQ(fixture.power.batteryReads, 2);
  EXPECT_EQ(fixture.power.switchedOff, 0);
  fixture.RunFor(2'000'000);
  EXPECT_EQ(fixture.power.batteryReads, 3);
  EXPECT_EQ(fixture.power.switchedOff, 1);
}

TEST(App, UsbPowerBetweenVoltageReadingsStartsTheLowCountAgain) {
  Calls calls;
  AppFixture fixture;
  fixture.power.external = false;
  fixture.power.switchOffUnderMv = 3400;
  fixture.power.battery.millivolts = 3300;
  ASSERT_TRUE(fixture.app.Show(new CountingScreen(calls)));
  fixture.app.Start();
  fixture.RunFor(65'000'000);
  fixture.power.external = true;
  fixture.RunFor(50'000'000);
  fixture.power.external = false;
  fixture.RunFor(120'000'000);
  EXPECT_EQ(fixture.power.batteryReads, 4);
  EXPECT_EQ(fixture.power.switchedOff, 0);
  fixture.RunFor(10'000'000);
  EXPECT_EQ(fixture.power.switchedOff, 1);
}

TEST(App, StartsTheLowCountAgainWhenBatteryPowerCannotBeConfirmed) {
  Calls calls;
  AppFixture fixture;
  fixture.power.canSleep = true;
  fixture.power.external = false;
  fixture.power.batteryConfirmed = false;
  fixture.power.switchOffUnderMv = 3400;
  fixture.power.battery.millivolts = 3300;
  ASSERT_TRUE(fixture.app.Show(new CountingScreen(calls)));
  fixture.app.Start();
  fixture.RunFor(119'000'000);
  EXPECT_EQ(fixture.power.confirmations, 0);
  fixture.RunFor(2'000'000);
  EXPECT_EQ(fixture.power.confirmations, 1);
  EXPECT_EQ(calls.sleeps, 0);
  EXPECT_EQ(fixture.power.switchedOff, 0);
  EXPECT_EQ(fixture.power.sleeps, 0);
  EXPECT_FALSE(fixture.app.Asleep());
  EXPECT_TRUE(fixture.Texts("power: ").empty());

  fixture.power.batteryConfirmed = true;
  fixture.RunFor(178'000'000);
  EXPECT_EQ(fixture.power.confirmations, 1);
  EXPECT_EQ(calls.sleeps, 0);
  fixture.RunFor(2'000'000);
  EXPECT_EQ(fixture.power.confirmations, 2);
  EXPECT_EQ(calls.sleeps, 1);
  EXPECT_EQ(fixture.power.switchedOff, 1);
}

TEST(App, RequiresFreshBatteryPowerForEachMenuSleepRequest) {
  Calls calls;
  AppFixture fixture;
  fixture.power.canSleep = true;
  ASSERT_TRUE(fixture.app.Show(new CountingScreen(calls)));
  fixture.app.Start();
  calls.sleepRequested = true;
  fixture.app.Tick();
  EXPECT_EQ(calls.sleeps, 0);
  fixture.power.external = false;
  fixture.power.batteryConfirmed = false;
  calls.sleepRequested = true;
  fixture.app.Tick();
  EXPECT_EQ(fixture.power.confirmations, 2);
  EXPECT_EQ(calls.sleeps, 0);

  // A refused request must not put the device to sleep later.
  fixture.power.batteryConfirmed = true;
  fixture.app.Tick();
  EXPECT_FALSE(fixture.app.Asleep());
  calls.sleepRequested = true;
  fixture.app.Tick();
  EXPECT_EQ(fixture.power.confirmations, 3);
  EXPECT_EQ(calls.sleeps, 1);
  EXPECT_EQ(fixture.power.sleeps, 1);
  EXPECT_EQ(fixture.power.switchedOff, 0);
  EXPECT_TRUE(fixture.app.Asleep());
}

TEST(App, SleepsWhereSwitchingOffLeavesTheDeviceOn) {
  Calls calls;
  AppFixture fixture;
  fixture.power.external = false;
  fixture.power.canSleep = true;
  fixture.power.switchOffUnderMv = 3400;
  fixture.power.battery.millivolts = 3300;
  ASSERT_TRUE(fixture.app.Show(new CountingScreen(calls)));
  fixture.app.Start();
  fixture.RunFor(130'000'000);
  // The fake's SwitchOff() returns, as a device's does if it fails.
  EXPECT_EQ(fixture.power.switchedOff, 1);
  EXPECT_EQ(fixture.power.sleeps, 1);
  EXPECT_TRUE(fixture.app.Asleep());
}

TEST(App, StaysOnWithALowBatteryOnUsbPowerOrWhereThePortNamesNoVoltageOrTheReadingFails) {
  for (const int why : {0, 1, 2}) {
    Calls calls;
    AppFixture fixture;
    fixture.power.external = why == 0;
    fixture.power.switchOffUnderMv = why == 1 ? 0 : 3400;
    fixture.power.battery.millivolts = why == 2 ? 0 : 3000;
    fixture.power.battery.ok = why != 2;
    ASSERT_TRUE(fixture.app.Show(new CountingScreen(calls)));
    fixture.app.Start();
    fixture.RunFor(300'000'000);
    EXPECT_EQ(calls.sleeps, 0) << why;
    EXPECT_EQ(fixture.power.switchedOff, 0) << why;
    EXPECT_FALSE(fixture.app.Asleep()) << why;
  }
}

TEST(App, LeavesALowBatteryToTheCheckInAFirmwareWithOne) {
  Calls calls;
  AppFixture fixture;
  fixture.power.external = false;
  fixture.power.switchOffUnderMv = 3400;
  fixture.power.battery.millivolts = 3000;
  ASSERT_TRUE(fixture.app.Add(new CountingCheck(calls)));
  fixture.app.Start();
  fixture.RunFor(300'000'000);
  EXPECT_EQ(fixture.power.switchedOff, 0);
  EXPECT_FALSE(fixture.app.Asleep());
}

TEST(App, StaysAwakeForAsLongAsTheScreenNamesNoTime) {
  Calls calls;
  AppFixture fixture;
  fixture.power.canSleep = true;
  fixture.power.external = false;
  ASSERT_TRUE(fixture.app.Show(new CountingScreen(calls)));
  fixture.app.Start();
  fixture.RunFor(30'000'000);
  EXPECT_FALSE(fixture.app.Asleep());
  EXPECT_EQ(fixture.power.starts, 0) << "nothing needs the port";

  // The count begins when the screen returns a time, as the book viewer does
  // after its tour.
  calls.sleepAfterUs = 10'000'000;
  fixture.RunFor(9'000'000);
  EXPECT_FALSE(fixture.app.Asleep());
  fixture.RunFor(1'500'000);
  EXPECT_TRUE(fixture.app.Asleep());
}

TEST(App, StaysAwakeWithNobodyUsingItWhereTheDeviceCannotSleep) {
  Calls calls;
  calls.sleepAfterUs = 10'000'000;
  AppFixture fixture;
  fixture.power.external = false;
  ASSERT_TRUE(fixture.app.Show(new CountingScreen(calls)));
  fixture.app.Start();
  fixture.RunFor(30'000'000);
  EXPECT_EQ(calls.sleeps, 0);
  EXPECT_FALSE(fixture.app.Asleep());
  EXPECT_EQ(fixture.power.starts, 0);
}

TEST(App, LeavesTheTestPatternOnForAsLongAsNobodyPresses) {
  AppFixture fixture;
  fixture.power.canSleep = true;
  fixture.power.external = false;
  fixture.app.Start();
  fixture.RunFor(bn::reader::BookViewer::kSleepAfterUs + 1'000'000);
  EXPECT_FALSE(fixture.app.Asleep());
}

TEST(App, PutsTheDeviceToSleepTenMinutesAfterTheLastPressInABook) {
  EXPECT_EQ(bn::reader::BookViewer::kSleepAfterUs, 600'000'000u);
  AppFixture fixture;
  fixture.power.canSleep = true;
  fixture.power.external = false;
  ASSERT_NE(bn::reader::ViewBook(fixture.app), nullptr);
  fixture.app.Start();
  fixture.RunFor(bn::reader::BookViewer::kSleepAfterUs - 1'000'000);
  EXPECT_FALSE(fixture.app.Asleep());
  fixture.RunFor(1'500'000);
  EXPECT_TRUE(fixture.app.Asleep());

  // A viewer that is given another time uses it, and 0 means never.
  AppFixture never;
  never.power.canSleep = true;
  never.power.external = false;
  ASSERT_NE(bn::reader::ViewBook(never.app, false, {}, {}, true, 0), nullptr);
  never.app.Start();
  never.RunFor(bn::reader::BookViewer::kSleepAfterUs + 1'000'000);
  EXPECT_FALSE(never.app.Asleep());
}

TEST(App, LeavesThePowerButtonToTheChecksWhenThereAreAny) {
  Calls calls;
  AppFixture fixture;
  fixture.power.canSleep = true;
  ASSERT_TRUE(fixture.app.Add(new CountingCheck(calls)));
  fixture.app.Start();
  fixture.RunFor(15'000'000);
  ASSERT_EQ(calls.begins, 1);

  // The press runs the checks again, and the hold does not put the device to
  // sleep.
  fixture.input.PressAndHold(bn::core::Button::kPower, fixture.clock.now);
  fixture.RunFor(100'000);
  EXPECT_EQ(calls.begins, 2);
  EXPECT_EQ(fixture.power.sleeps, 0);
  EXPECT_FALSE(fixture.app.Asleep());
}

TEST(App, SleepsWhenThereIsNoPanelToPutToSleepFirst) {
  AppFixture fixture;  // The panel cannot be set up.
  fixture.power.canSleep = true;
  fixture.app.Start();
  fixture.RunFor(100'000);
  fixture.input.PressAndHold(bn::core::Button::kPower, fixture.clock.now);
  fixture.RunFor(100'000);
  EXPECT_EQ(fixture.power.sleeps, 1);
  EXPECT_TRUE(fixture.app.Asleep());
}

TEST(App, ReportsButtonsThatCannotBeRead) {
  AppFixture fixture;
  fixture.input.present = false;
  fixture.app.Start();
  fixture.RunFor(5'100'000);
  EXPECT_NE(fixture.Metrics().find("input_ok=0["), std::string::npos) << fixture.Metrics();
}

TEST(App, InstallsItsTracerWhileItLives) {
  {
    AppFixture fixture;
    fixture.app.Start();
    EXPECT_NE(bn::core::ActiveTracer(), nullptr);
  }
  EXPECT_EQ(bn::core::ActiveTracer(), nullptr);
}

TEST(App, MeasuresTheScreenAndTheWholeTurnWithoutCountingThePause) {
  Calls screen;
  Calls check;
  AppFixture fixture;
  screen.clock = &fixture.clock;
  screen.tickUs = 5'000;
  check.clock = &fixture.clock;
  check.tickUs = 15'001;
  ASSERT_TRUE(fixture.app.Show(new CountingScreen(screen)));
  ASSERT_TRUE(fixture.app.Add(new CountingCheck(check)));
  fixture.app.Start();
  fixture.app.Tick();
  fixture.clock.now += 5'000'000;
  fixture.app.Tick();
  fixture.app.Flush();
  const auto metrics = fixture.Metrics();
  EXPECT_NE(metrics.find("turn_us=20001["), std::string::npos) << metrics;
  EXPECT_NE(metrics.find("screen_us=5000["), std::string::npos) << metrics;
  EXPECT_NE(metrics.find("turns_over_5ms="), std::string::npos);
  EXPECT_NE(metrics.find("turns_over_20ms="), std::string::npos);
  int turns = 0;
  for (const auto& [id, arg] : fixture.TraceRecords()) {
    if (id == std::to_underlying(bn::reader::kSpanAppTurn)) {
      ++turns;
      EXPECT_EQ(arg, 5000U);
    }
  }
  EXPECT_EQ(turns, BN_TRACE_LEVEL >= 3 ? 2 : 0);
}

TEST(App, TickSendsTheStartSpanAndAHeartbeatEverySecond) {
  AppFixture fixture;
  fixture.app.Start();
  fixture.RunFor(3'500'000);

  // The start, the panel that does not answer because the fixture has none, the
  // start of storage, and then the heartbeats.
  auto records = fixture.TraceRecords();
#if BN_TRACE_LEVEL >= 3
  std::erase_if(records, [](const auto& item) { return item.first == std::to_underlying(bn::reader::kSpanAppTurn); });
#endif
  ASSERT_EQ(records.size(), 6u);
  EXPECT_EQ(records[0].first, kStartId);
  EXPECT_EQ(records[1], (std::pair<std::uint16_t, std::uint32_t>{kPanelFailedId, 0}));
  EXPECT_EQ(records[2].first, std::to_underlying(bn::reader::kSpanStorageStart));
  EXPECT_EQ(records[3], (std::pair<std::uint16_t, std::uint32_t>{kHeartbeatId, 1}));
  EXPECT_EQ(records[4], (std::pair<std::uint16_t, std::uint32_t>{kHeartbeatId, 2}));
  EXPECT_EQ(records[5], (std::pair<std::uint16_t, std::uint32_t>{kHeartbeatId, 3}));
}

TEST(App, SendsMetricsEveryFiveSeconds) {
  AppFixture fixture;
  fixture.app.Start();
  fixture.RunFor(4'900'000);
  EXPECT_TRUE(fixture.ItemsOfType(FrameType::kMetrics).empty());

  fixture.RunFor(5'200'000);
  const auto metrics = fixture.ItemsOfType(FrameType::kMetrics);
  ASSERT_FALSE(metrics.empty());
  // Two reports. Each can span several frames, all with the same time.
  std::set<std::uint32_t> times;
  for (const StreamItem& item : metrics) {
    times.insert(item.TimeUs());
  }
  EXPECT_EQ(times.size(), 2u);
  EXPECT_NE(fixture.Metrics().find("app_ticks="), std::string::npos);
  EXPECT_NE(fixture.Metrics().find("trace_dropped=0[0..0]"), std::string::npos);
}

TEST(App, ReportsHeapAndStackLevelsWithTheMetrics) {
  AppFixture fixture;
  fixture.memory.heap =
      bn::core::HeapStats{.freeBytes = 120'000, .largestFreeBlock = 90'000, .lowestFreeBytes = 77'000};
  fixture.memory.stackHeadroom = 2'100;
  fixture.app.Start();
  fixture.RunFor(5'100'000);

  const std::string metrics = fixture.Metrics();
  EXPECT_NE(metrics.find("heap_free=120000["), std::string::npos) << metrics;
  EXPECT_NE(metrics.find("heap_largest_block=90000["), std::string::npos) << metrics;
  EXPECT_NE(metrics.find("heap_low_water=77000["), std::string::npos) << metrics;
  EXPECT_NE(metrics.find("stack_headroom=2100["), std::string::npos) << metrics;
}

TEST(App, ReportsThePsramHeapSeparatelyFromTheChipsOwnHeap) {
  AppFixture fixture;
  fixture.memory.heap =
      bn::core::HeapStats{.freeBytes = 180'000, .largestFreeBlock = 110'000, .lowestFreeBytes = 150'000};
  fixture.memory.psram =
      bn::core::HeapStats{.freeBytes = 7'900'000, .largestFreeBlock = 7'800'000, .lowestFreeBytes = 7'700'000};
  fixture.app.Start();
  fixture.RunFor(5'100'000);

  const std::string metrics = fixture.Metrics();
  EXPECT_NE(metrics.find("heap_free=180000["), std::string::npos) << metrics;
  EXPECT_NE(metrics.find("psram_free=7900000["), std::string::npos) << metrics;
  EXPECT_NE(metrics.find("psram_largest_block=7800000["), std::string::npos) << metrics;
  EXPECT_NE(metrics.find("psram_low_water=7700000["), std::string::npos) << metrics;
}

TEST(App, SamplesMemoryOncePerMetricsReportAndTracesIt) {
  AppFixture fixture;
  fixture.app.Start();
  fixture.RunFor(4'900'000);
  EXPECT_EQ(fixture.memory.heapReads, 0);

  fixture.RunFor(5'300'000);
  EXPECT_EQ(fixture.memory.heapReads, 2);

  int sampleSpans = 0;
  for (const auto& [id, arg] : fixture.TraceRecords()) {
    sampleSpans += id == std::to_underlying(bn::reader::kSpanSampleMemory) ? 1 : 0;
  }
  EXPECT_EQ(sampleSpans, 2);
}

TEST(App, SendsBufferedTraceBeforeTheMetricsOfTheSameTick) {
  AppFixture fixture;
  fixture.app.Start();
  fixture.RunFor(5'100'000);

  // The fifth heartbeat, the memory sample, and the first metrics report are in
  // the same tick. The trace records came first, so they must arrive first.
  const std::vector<StreamItem> items = fixture.Items();
  std::size_t metricsAt = items.size();
  for (std::size_t i = 0; i < items.size(); ++i) {
    if (items[i].isFrame && items[i].type == FrameType::kMetrics) {
      metricsAt = i;
      break;
    }
  }
  ASSERT_LT(metricsAt, items.size());

  std::vector<std::uint16_t> idsBefore;
  std::vector<std::uint32_t> argsBefore;
  for (std::size_t i = 0; i < metricsAt; ++i) {
    if (!items[i].isFrame || items[i].type != FrameType::kTrace) {
      continue;
    }
    const std::span<const std::uint8_t> payload(items[i].payload);
    for (std::size_t at = 4; at + bn::core::kWireRecordSize <= payload.size(); at += bn::core::kWireRecordSize) {
      const auto id = bn::core::LoadLe16(payload.subspan(at + 12).first<2>());
#if BN_TRACE_LEVEL >= 3
      if (id == std::to_underlying(bn::reader::kSpanAppTurn)) {
        continue;
      }
#endif
      idsBefore.push_back(id);
      argsBefore.push_back(bn::core::LoadLe32(payload.subspan(at + 8).first<4>()));
    }
  }
  // The start, the panel that does not answer, the start of storage, heartbeats
  // 1 to 5, and the memory sample.
  ASSERT_EQ(idsBefore.size(), 9u);
  EXPECT_EQ(idsBefore[7], kHeartbeatId);
  EXPECT_EQ(argsBefore[7], 5u);
  EXPECT_EQ(idsBefore[8], std::to_underlying(bn::reader::kSpanSampleMemory));
}

TEST(App, KeepsTraceWhileTheSerialLineIsBlockedAndSendsItLater) {
  AppFixture fixture;
  fixture.app.Start();
  fixture.sink.full = true;
  fixture.RunFor(3'200'000);
  EXPECT_TRUE(fixture.ItemsOfType(FrameType::kTrace).empty());

  fixture.sink.full = false;
  fixture.app.Flush();
  auto records = fixture.TraceRecords();
#if BN_TRACE_LEVEL >= 3
  std::erase_if(records, [](const auto& item) { return item.first == std::to_underlying(bn::reader::kSpanAppTurn); });
#endif
  ASSERT_EQ(records.size(), 6u);
  EXPECT_EQ(records[0].first, kStartId);
  EXPECT_EQ(records[5], (std::pair<std::uint16_t, std::uint32_t>{kHeartbeatId, 3}));
}

TEST(App, IsIdleOnlyWhenNoWorkIsPending) {
  AppFixture fixture;
  fixture.display.present = true;
  EXPECT_TRUE(fixture.app.Idle()) << "not started";
  fixture.app.Start();
  EXPECT_FALSE(fixture.app.Idle()) << "the panel is busy with the first picture";
  fixture.RunFor(100'000);  // Writes the first picture and starts its refresh.
  EXPECT_FALSE(fixture.app.Idle());
  fixture.display.busy = false;
  fixture.RunFor(200'000);
  EXPECT_TRUE(fixture.app.Idle());

  // A press counts as work until its refresh ends.
  fixture.input.Press(bn::core::Button::kDown, fixture.clock.now);
  fixture.app.Tick();
  EXPECT_FALSE(fixture.app.Idle());
  fixture.display.busy = false;
  fixture.RunFor(200'000);
  EXPECT_TRUE(fixture.app.Idle());

  // The application is not idle while a check is working.
  Calls work{.working = true};
  AppFixture checking;
  ASSERT_TRUE(checking.app.Add(new CountingCheck(work)));
  checking.app.Start();
  EXPECT_FALSE(checking.app.Idle());
  checking.RunFor(100'000);
  EXPECT_FALSE(checking.app.Idle());
  work.working = false;
  EXPECT_TRUE(checking.app.Idle());

  // With the drawing viewer in place of the test pattern, the application is
  // never idle, because that viewer does not report when the panel is at rest.
  AppFixture viewing;
  viewing.display.present = true;
  bn::reader::ViewDrawings(viewing.app, bn::reader::DrawingViewer::kFolder);
  viewing.app.Start();
  viewing.display.busy = false;
  viewing.RunFor(2'000'000);
  EXPECT_FALSE(viewing.app.Idle());

  // After the device is asleep, the application does nothing more, whichever
  // screen had the panel.
  AppFixture slept;  // The panel cannot be set up.
  slept.power.canSleep = true;
  bn::reader::ViewDrawings(slept.app, bn::reader::DrawingViewer::kFolder);
  slept.app.Start();
  slept.RunFor(100'000);
  EXPECT_FALSE(slept.app.Idle());
  slept.input.PressAndHold(bn::core::Button::kPower, slept.clock.now);
  slept.RunFor(100'000);
  ASSERT_TRUE(slept.app.Asleep());
  EXPECT_TRUE(slept.app.Idle());

  // A crash report that the application cannot send, because nothing reads the
  // serial line, does not keep the application from being idle. Otherwise, a
  // device on battery power would never rest.
  AppFixture crashed;
  crashed.crash.report = bn::test::SampleCrashReport();
  crashed.crash.hasReport = true;
  crashed.sink.full = true;
  crashed.app.Start();
  crashed.RunFor(200'000);
  EXPECT_TRUE(crashed.app.Idle());
  // The application still sends the report after something reads the line.
  crashed.sink.full = false;
  crashed.RunFor(2'000'000);
  EXPECT_EQ(crashed.CrashBytes().size(), bn::core::EncodedCrashReportSize(crashed.crash.report));
}

TEST(App, RunsAnyCheckItIsGivenAndDestroysItWithItself) {
  Calls calls;
  {
    AppFixture fixture;
    ASSERT_TRUE(fixture.app.Add(new CountingCheck(calls)));
    EXPECT_EQ(calls.begins, 0);
    fixture.app.Start();
    EXPECT_EQ(calls.begins, 1);
    fixture.RunFor(100'000);
    EXPECT_EQ(calls.ticks, 2);
    fixture.input.Press(bn::core::Button::kLeft, fixture.clock.now);
    fixture.app.Tick();
    EXPECT_GT(calls.inputs, 0);
    EXPECT_EQ(calls.begins, 1);
    // A press of Power begins the check again.
    fixture.input.Press(bn::core::Button::kPower, fixture.clock.now);
    fixture.app.Tick();
    EXPECT_EQ(calls.begins, 2);
    EXPECT_FALSE(calls.destroyed);
  }
  EXPECT_TRUE(calls.destroyed);
}

TEST(App, BeginsWithoutACardOnlyTheChecksThatBeginWithoutStorage) {
  Calls needsCard;
  Calls needsNone;
  AppFixture fixture;
  fixture.storage.present = false;
  ASSERT_TRUE(fixture.app.Add(new CountingCheck(needsCard)));
  ASSERT_TRUE(fixture.app.Add(new CountingCheck(needsNone, true)));
  fixture.app.Start();
  EXPECT_EQ(needsCard.begins, 0);
  EXPECT_EQ(needsNone.begins, 1);
  // A press of Power begins every check, whatever storage answers.
  fixture.input.Press(bn::core::Button::kPower, fixture.clock.now);
  fixture.app.Tick();
  EXPECT_EQ(needsCard.begins, 1);
  EXPECT_EQ(needsNone.begins, 2);
}

TEST(App, TakesNoMoreChecksThanItHasRoomFor) {
  std::array<Calls, bn::reader::App::kMostChecks> taken;
  Calls refused;
  AppFixture fixture;
  for (Calls& calls : taken) {
    ASSERT_TRUE(fixture.app.Add(new CountingCheck(calls)));
  }
  EXPECT_FALSE(fixture.app.Add(new CountingCheck(refused)));
  EXPECT_TRUE(refused.destroyed) << "the application destroys a check that it does not take";
  EXPECT_FALSE(fixture.app.Add(nullptr));
  fixture.app.Start();
  for (const Calls& calls : taken) {
    EXPECT_EQ(calls.begins, 1);
    EXPECT_FALSE(calls.destroyed);
  }
}

// Logs each Begin() and Tick(), with the check's name. It shares the log with
// other checks, so that a test sees the order of the calls.
class LoggingCheck final : public bn::reader::DeviceCheck {
 public:
  LoggingCheck(std::vector<std::string>& log, char name) noexcept : log_(log), name_(name) {}
  LoggingCheck(const LoggingCheck&) = delete;
  LoggingCheck& operator=(const LoggingCheck&) = delete;
  ~LoggingCheck() override = default;

  void Begin() noexcept override { log_.push_back(std::string("begin ") + name_); }
  void Tick() noexcept override { log_.push_back(std::string("tick ") + name_); }
  bool Working() const noexcept override { return false; }

 private:
  std::vector<std::string>& log_;
  char name_;
};

TEST(App, BeginsAndRunsItsChecksInTheOrderItWasGivenThem) {
  // The names are not in alphabetical order, so that a test sees the order in
  // which it added the checks.
  std::vector<std::string> log;
  AppFixture fixture;
  for (const char name : {'c', 'a', 'b'}) {
    ASSERT_TRUE(fixture.app.Add(new LoggingCheck(log, name)));
  }
  const std::vector<std::string> inOrder = {"begin c", "begin a", "begin b", "tick c", "tick a", "tick b"};
  fixture.app.Start();
  fixture.app.Tick();
  EXPECT_EQ(log, inOrder);
  // A press of Power begins them again, in the same order.
  log.clear();
  fixture.input.Press(bn::core::Button::kPower, fixture.clock.now);
  fixture.app.Tick();
  EXPECT_EQ(log, inOrder);
}

TEST(App, ShowsTheScreenItIsGivenAndTakesNoSecond) {
  Calls first;
  Calls second;
  {
    AppFixture fixture;
    ASSERT_TRUE(fixture.app.Show(new CountingScreen(first)));
    EXPECT_FALSE(fixture.app.Show(new CountingScreen(second)));
    EXPECT_TRUE(second.destroyed) << "the application destroys a screen that it does not take";
    EXPECT_FALSE(fixture.app.Show(nullptr));
    fixture.app.Start();
    EXPECT_EQ(first.starts, 1);
    fixture.RunFor(100'000);
    EXPECT_EQ(first.ticks, 2);
    fixture.input.Press(bn::core::Button::kLeft, fixture.clock.now);
    fixture.app.Tick();
    EXPECT_GT(first.inputs, 0);
    EXPECT_TRUE(fixture.power.modesAsked.empty()) << "the screen does not want light sleep";
    EXPECT_FALSE(first.destroyed);
  }
  EXPECT_TRUE(first.destroyed);
}

TEST(App, AsksTheDeviceToSleepLightlyForAnyScreenThatWantsIt) {
  Calls calls;
  AppFixture fixture;
  ASSERT_TRUE(fixture.app.Show(new CountingScreen(calls, true)));
  fixture.app.Start();
  EXPECT_EQ(fixture.power.modesAsked, std::vector<bn::core::PowerMode>{bn::core::PowerMode::kLightSleep});
  EXPECT_TRUE(fixture.app.SleepsLightly());
}

// Returns the lines that the application logged about the battery.
std::vector<std::string> BatteryLines(const AppFixture& fixture) {
  std::vector<std::string> lines;
  for (const StreamItem& item : fixture.ItemsOfType(FrameType::kText)) {
    if (item.Text().starts_with("battery: ")) {
      lines.push_back(item.Text());
    }
  }
  return lines;
}

// A battery of 1,000 mAh whose voltage falls 10 mV for each tenth of its
// charge, from 4,100 mV full to 4,000 mV empty.
constexpr bn::core::BatteryModel kTestBattery = {
    .capacityMah = 1000,
    .millivoltsAtTenths = {4000, 4010, 4020, 4030, 4040, 4050, 4060, 4070, 4080, 4090, 4100},
};

bn::core::BatteryCurrent CountedOut(std::int16_t mah) {
  return {.ok = true, .milliamps = -45, .remainingMah = 1000, .fullMah = 3000, .percent = 33, .countedOutMah = mah};
}

TEST(App, ReadsTheBatteryOnceAMinuteAndLogsItsLevelWhenItChanges) {
  AppFixture fixture;
  fixture.power.model = &kTestBattery;
  fixture.power.external = false;
  fixture.power.current = CountedOut(500);
  fixture.power.battery.millivolts = 4070;
  fixture.app.Start();
  fixture.RunFor(100'000);
  EXPECT_EQ(fixture.power.starts, 1);
  EXPECT_EQ(fixture.power.currentReads, 1);
  EXPECT_EQ(BatteryLines(fixture),
            std::vector<std::string>{"battery: 70 percent, from the voltage at the start; 300 mAh used since full; "
                                     "a count of 500 mAh, 4070 mV; the gauge reports 33 percent"});

  // A minute later, the gauge has counted 10 mAh more, which makes the level
  // one percent lower.
  fixture.power.current = CountedOut(510);
  fixture.RunFor(30'000'000);
  EXPECT_EQ(fixture.power.currentReads, 1);
  fixture.RunFor(30'000'000);
  EXPECT_EQ(fixture.power.currentReads, 2);
  // The level is the same, so the application logs nothing more.
  fixture.RunFor(60'000'000);
  EXPECT_EQ(fixture.power.currentReads, 3);
  std::vector<std::string> lines = BatteryLines(fixture);
  ASSERT_EQ(lines.size(), 2u);
  EXPECT_EQ(lines[1],
            "battery: 69 percent, from the voltage at the start; 310 mAh used since full; a count of 510 mAh, "
            "4070 mV; the gauge reports 33 percent");

  // When the charge is done, the battery is full, and the application counts
  // from there.
  fixture.power.external = true;
  fixture.power.chargeDone = true;
  fixture.power.current = CountedOut(40);
  fixture.RunFor(60'000'000);
  lines = BatteryLines(fixture);
  ASSERT_EQ(lines.size(), 3u);
  EXPECT_EQ(lines[2],
            "battery: 100 percent, from the last full charge; 0 mAh used since full; a count of 40 mAh, 4070 mV; "
            "the gauge reports 33 percent");
}

TEST(App, SaysTheBatteryHasNoLevelWhileItChargesBeforeItsFirstFullCharge) {
  AppFixture fixture;  // On USB power.
  fixture.power.model = &kTestBattery;
  fixture.power.current = CountedOut(800);
  fixture.app.Start();
  fixture.RunFor(100'000);
  EXPECT_EQ(BatteryLines(fixture),
            std::vector<std::string>{"battery: no level until the charge is done or USB power goes; a count of 800 "
                                     "mAh, 4000 mV; the gauge reports 33 percent"});
}

TEST(App, WorksOutTheBatterysLevelFromItsVoltageOnADeviceWithoutAGauge) {
  AppFixture fixture;
  fixture.power.model = &kTestBattery;
  fixture.power.external = false;
  fixture.power.battery.millivolts = 4070;
  fixture.app.Start();
  fixture.RunFor(100'000);
  EXPECT_EQ(fixture.app.Battery().Percent(), std::optional<std::uint8_t>{70});
  EXPECT_EQ(BatteryLines(fixture), std::vector<std::string>{"battery: 70 percent, from the voltage alone; 4070 mV"});

  // On USB power, the voltage does not show the level until the charge is done.
  fixture.power.external = true;
  fixture.power.battery.millivolts = 4095;
  fixture.RunFor(60'000'000);
  EXPECT_EQ(fixture.app.Battery().Percent(), std::nullopt);
  fixture.power.chargeDone = true;
  fixture.RunFor(60'000'000);
  EXPECT_EQ(fixture.app.Battery().Percent(), std::optional<std::uint8_t>{100});
  const std::vector<std::string> lines = BatteryLines(fixture);
  ASSERT_EQ(lines.size(), 3u);
  EXPECT_EQ(lines[1], "battery: no level until the charge is done or USB power goes; 4095 mV");
  EXPECT_EQ(lines[2], "battery: 100 percent, from the last full charge; 4095 mV");
}

TEST(App, ShowsThePercentageOfAGaugeThatKnowsItsBattery) {
  AppFixture fixture;
  fixture.power.model = &kTestBattery;
  fixture.power.gaugePercent = 41;
  fixture.app.Start();
  fixture.RunFor(100'000);
  EXPECT_EQ(fixture.app.Battery().Percent(), std::optional<std::uint8_t>{41});
  EXPECT_EQ(BatteryLines(fixture), std::vector<std::string>{"battery: 41 percent, from the gauge; 4000 mV"});
}

TEST(App, HasNoBatteryLevelWhileTheVoltageCannotBeRead) {
  AppFixture fixture;
  fixture.power.model = &kTestBattery;
  fixture.power.external = false;
  fixture.power.battery = {};
  fixture.app.Start();
  fixture.RunFor(100'000);
  EXPECT_EQ(fixture.app.Battery().Percent(), std::nullopt);
  EXPECT_TRUE(BatteryLines(fixture).empty());
}

TEST(App, LeavesTheBatteryAloneOnADeviceWhosePortHasNoModelOfIt) {
  AppFixture fixture;
  fixture.power.current = CountedOut(500);
  fixture.app.Start();
  fixture.RunFor(180'000'000, 1'000'000);
  EXPECT_EQ(fixture.power.starts, 0);
  EXPECT_EQ(fixture.power.currentReads, 0);
  EXPECT_TRUE(BatteryLines(fixture).empty());
  EXPECT_EQ(fixture.app.Battery().Percent(), std::nullopt);
}

TEST(Version, IsNotEmpty) { EXPECT_GT(std::strlen(bn::reader::Version()), 0u); }

TEST(App, ViewsBooksWithTheJustificationItIsGivenAndRejectsAnUnknownOne) {
  for (const auto& [name, justification] :
       {std::pair<std::string_view, bn::layout::Justification>{"", bn::layout::Justification::kRagged},
        {"ragged", bn::layout::Justification::kRagged},
        {"book", bn::layout::Justification::kAsTheBook},
        {"justified", bn::layout::Justification::kJustified}}) {
    AppFixture fixture;
    const bn::reader::BookViewer* const bookViewer = bn::reader::ViewBook(fixture.app, false, name);
    ASSERT_NE(bookViewer, nullptr) << name;
    EXPECT_EQ(bookViewer->Justification(), justification) << name;
  }
  AppFixture fixture;
  EXPECT_EQ(bn::reader::ViewBook(fixture.app, false, "sideways"), nullptr);
  // The application still has no screen, so it accepts the next one.
  EXPECT_NE(bn::reader::ViewBook(fixture.app, false, "ragged"), nullptr);
}

TEST(App, ViewsBooksWithTheDefaultMarginUnlessItIsGivenAnother) {
  {
    AppFixture fixture;
    const bn::reader::BookViewer* const bookViewer = bn::reader::ViewBook(fixture.app);
    ASSERT_NE(bookViewer, nullptr);
    EXPECT_EQ(bookViewer->Margin(), 8);
  }
  AppFixture fixture;
  const bn::reader::BookViewer* const bookViewer = bn::reader::ViewBook(fixture.app, false, {}, 30);
  ASSERT_NE(bookViewer, nullptr);
  EXPECT_EQ(bookViewer->Margin(), 30);
}

TEST(App, LabelsTheButtonsBelowThePageOnADeviceThatHasThemThere) {
  for (const bool has : {false, true}) {
    AppFixture books(0, has);
    const bn::reader::BookViewer* const bookViewer = bn::reader::ViewBook(books.app);
    ASSERT_NE(bookViewer, nullptr);
    EXPECT_EQ(bookViewer->ButtonRow(), has);
    AppFixture controls(0, has);
    const bn::reader::ControlsViewer* const controlsViewer = bn::reader::ViewControls(controls.app);
    ASSERT_NE(controlsViewer, nullptr);
    EXPECT_EQ(controlsViewer->ButtonRow(), has);
  }
}

}  // namespace
