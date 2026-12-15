#include "reader/app.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "core/endian.h"
#include "crash_fakes.h"
#include "display_fakes.h"
#include "font_image.h"
#include "hw/plane_panel.h"
#include "hw/trace_ids.h"
#include "input_fakes.h"
#include "memory_fakes.h"
#include "power_fakes.h"
#include "reader/book_check.h"
#include "reader/book_viewer.h"
#include "reader/card_paths.h"
#include "reader/drawing_viewer.h"
#include "reader/import_check.h"
#include "reader/layout_check.h"
#include "reader/pages_check.h"
#include "reader/text_viewer.h"
#include "reader/trace_ids.h"
#include "storage_fakes.h"
#include "stream_fakes.h"
#include "test_books.h"
#include "test_bundles.h"
#include "trace_fakes.h"
#include "zip_builder.h"

namespace {

using bn::core::FrameType;
using bn::test::StreamItem;

struct AppFixture {
  AppFixture() = default;
  // A device whose heap allocates that much PSRAM for an ordinary request.
  explicit AppFixture(std::size_t psram) : heapPsramBytes(psram) {}

  std::size_t heapPsramBytes = 0;  // None, as on an X4.
  bn::test::FakeClock clock;
  bn::test::FakeSync sync;
  bn::test::FakeSink sink;
  bn::test::FakeMemoryProbe memory;
  bn::test::FakeCrashStore crash;
  bn::test::FakeDisplay display;  // Absent unless a test says otherwise.
  bn::hw::PlanePanel panel{display, clock};
  bn::test::FakeInput input;
  bn::test::FakeStorage storage;  // A card with nothing on it.
  bn::core::MemoryByteMap fonts;  // No fonts image unless a test provides one.
  bn::test::FakePower power;      // Cannot sleep unless a test says otherwise.
  bn::reader::App app{bn::reader::Services{.clock = clock,
                                           .traceSync = sync,
                                           .serial = sink,
                                           .memory = memory,
                                           .crash = crash,
                                           .display = panel,
                                           .input = input,
                                           .storage = storage,
                                           .fonts = fonts,
                                           .power = power,
                                           .startCause = bn::core::StartCause::kWatchdog,
                                           .heapPsramBytes = heapPsramBytes}};

  // The bytes of every crash frame sent so far, joined, after checking that
  // each piece continues the one before.
  std::vector<std::uint8_t> CrashBytes() const {
    std::vector<std::uint8_t> joined;
    for (const StreamItem& item : ItemsOfType(FrameType::kCrash)) {
      const std::span<const std::uint8_t> payload(item.payload);
      EXPECT_GT(payload.size(), 4u);
      if (payload.size() <= 4) {
        continue;
      }
      EXPECT_EQ(bn::core::LoadLe16(payload.subspan(0).first<2>()), joined.size());
      joined.insert(joined.end(), payload.begin() + 4, payload.end());
    }
    return joined;
  }

  // Everything sent in metrics frames so far, joined into one line.
  std::string Metrics() const {
    std::string all;
    for (const StreamItem& item : ItemsOfType(FrameType::kMetrics)) {
      all += (all.empty() ? "" : " ") + item.Text();
    }
    return all;
  }

  std::vector<StreamItem> Items() const { return bn::test::ParseStream(sink.received); }

  // Every line of text sent so far that begins with `prefix`.
  std::vector<std::string> Texts(std::string_view prefix) const {
    std::vector<std::string> found;
    for (const StreamItem& item : ItemsOfType(FrameType::kText)) {
      if (std::string text = item.Text(); text.starts_with(prefix)) {
        found.push_back(std::move(text));
      }
    }
    return found;
  }

  std::vector<StreamItem> ItemsOfType(FrameType type) const {
    std::vector<StreamItem> matching;
    for (StreamItem& item : Items()) {
      if (item.isFrame && item.type == type) {
        matching.push_back(std::move(item));
      }
    }
    return matching;
  }

  // The (id, arg) of every trace record sent so far.
  std::vector<std::pair<std::uint16_t, std::uint32_t>> TraceRecords() const {
    std::vector<std::pair<std::uint16_t, std::uint32_t>> records;
    for (const StreamItem& item : ItemsOfType(FrameType::kTrace)) {
      const std::span<const std::uint8_t> payload(item.payload);
      for (std::size_t at = 4; at + bn::core::kWireRecordSize <= payload.size(); at += bn::core::kWireRecordSize) {
        records.emplace_back(bn::core::LoadLe16(payload.subspan(at + 12).first<2>()),
                             bn::core::LoadLe32(payload.subspan(at + 8).first<4>()));
      }
    }
    return records;
  }

  // Advances the clock in small steps, ticking each time, like a main loop.
  void RunFor(std::uint64_t microseconds, std::uint64_t step = 50'000) {
    for (std::uint64_t elapsed = 0; elapsed < microseconds; elapsed += step) {
      clock.now += step;
      app.Tick();
    }
  }
};

constexpr auto kStartId = std::to_underlying(bn::reader::kSpanAppStart);
constexpr auto kHeartbeatId = std::to_underlying(bn::reader::kInstantHeartbeat);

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
  // The hello also carries why the device started, as its hardware reports it.
  ASSERT_GE(hello[0].payload.size(), 2u);
  EXPECT_EQ(hello[0].payload[1], std::to_underlying(bn::core::StartCause::kWatchdog));
}

TEST(App, SendsWhatTheHardwareReportsOfTheStartRightAfterTheHello) {
  // Where the hardware reports nothing more, the application sends nothing more.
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

  // The application sends the first pieces when it starts, right after the
  // hello.
  const std::vector<StreamItem> atStart = fixture.Items();
  ASSERT_GE(atStart.size(), 2u);
  EXPECT_EQ(atStart[0].type, FrameType::kHello);
  EXPECT_EQ(atStart[1].type, FrameType::kCrash);
  // A full report is too much to send at once, so the ticks that follow send
  // the rest.
  EXPECT_LT(fixture.CrashBytes().size(), bn::core::EncodedCrashReportSize(fixture.crash.report));

  fixture.RunFor(500'000);
  bn::core::CrashReport decoded{};
  ASSERT_TRUE(bn::core::DecodeCrashReport(fixture.CrashBytes(), decoded));
  EXPECT_EQ(bn::core::CrashText(decoded.reason), "Load access fault");
  EXPECT_EQ(decoded.bootsSince, 3u);

  // The application sends it once per run.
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
  // With no screen other than the test pattern, no work is ever waiting.
  AppFixture plain;
  plain.display.present = true;
  plain.app.Start();
  EXPECT_EQ(plain.app.PauseUs(), bn::reader::App::kTurnPauseUs);

  // The drawing viewer, with drawings to draw: no pause while it draws, except
  // for one at least every kLongestRunUs, and a pause each turn once it has
  // drawn and shown them.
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
  fixture.app.ViewDrawings(bn::reader::DrawingViewer::kFolder, true);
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
  // At the end the application is at rest: the viewer has shown both drawings,
  // and the tour is over.
  EXPECT_FALSE(fixture.app.WorkWaiting());
  EXPECT_TRUE(std::all_of(pauses.end() - 50, pauses.end(),
                          [](std::uint64_t pause) { return pause == bn::reader::App::kTurnPauseUs; }));
}

TEST(App, DrawsTextWithTheFontsImageInPlaceOfTheTestPattern) {
  // A face with the letters a to e, and a card with a line of them.
  bn::test::ImageFace face = bn::test::EmptyFace(0, 0, 20);
  for (std::uint32_t letter = 'a'; letter <= 'e'; ++letter) {
    face.glyphs[letter] = bn::test::Block(40, 8, 10, 2);
  }
  face.glyphs[' '] = bn::test::Blank(20);
  const std::vector<std::uint8_t> image = bn::test::FontImageBytes({face});
  AppFixture fixture;
  fixture.fonts = bn::core::MemoryByteMap(image);
  fixture.display.present = true;
  fixture.display.levels = 4;
  fixture.display.Resize({.width = 200, .height = 120});
  const std::string text = "abc de\n\ncab\n";
  fixture.storage.Put("/layout/paragraphs.txt", {text.begin(), text.end()});
  EXPECT_EQ(fixture.app.TextsViewer(), nullptr);
  fixture.app.ViewText();
  ASSERT_NE(fixture.app.TextsViewer(), nullptr);
  fixture.app.Start();
  // No pause while the viewer lays out and writes the page; then the panel's
  // refresh, which ends at once here, and the gray pass after it.
  EXPECT_TRUE(fixture.app.WorkWaiting());
  EXPECT_EQ(fixture.app.PauseUs(), 0U);
  for (int turn = 0; turn < 200; ++turn) {
    fixture.clock.now += 1000;
    fixture.display.busy = false;
    fixture.app.Tick();
  }
  EXPECT_EQ(fixture.app.TextsViewer()->Shown(), 1U);
  EXPECT_EQ(fixture.app.TextsViewer()->Glyphs().size(), 8U);
  EXPECT_TRUE(fixture.app.TextsViewer()->GrayShown());
  EXPECT_EQ(fixture.display.Count(bn::test::FakeDisplay::Op::kRefresh), 1U);
  EXPECT_EQ(fixture.display.Count(bn::test::FakeDisplay::Op::kGrayRefresh), 1U);
  EXPECT_FALSE(fixture.app.WorkWaiting());
  EXPECT_EQ(fixture.app.PauseUs(), bn::reader::App::kTurnPauseUs);
  // The letters are dark gray: two levels of ink of three.
  EXPECT_EQ(fixture.display.LevelAt(bn::reader::TextViewer::kMargin + 2, bn::reader::TextViewer::kMargin + 8), 1);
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

  // A press, and then its release, which changes nothing.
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

  // The press is in the trace, from the button to the refresh.
  int presses = 0;
  int passes = 0;
  for (const auto& [id, arg] : fixture.TraceRecords()) {
    presses += id == std::to_underlying(bn::reader::kSpanPressToRefresh) ? 1 : 0;
    passes += id == std::to_underlying(bn::hw::kSpanPicturePass) ? 1 : 0;
  }
  EXPECT_EQ(presses, 1);
  // The first picture, the second, which the viewer writes ahead of the press,
  // and the third, which it writes after the press.
  EXPECT_EQ(passes, 3);
}

TEST(App, StepsThroughTheTestPatternAtATouchAsAtTheButtonItStandsFor) {
  AppFixture fixture;
  fixture.display.present = true;
  fixture.app.Start();
  fixture.RunFor(100'000);
  fixture.display.busy = false;
  fixture.RunFor(100'000);
  // On the right of the page: Down, the next picture. The finger's moves
  // and its lift, wherever they are, stand for no button.
  fixture.input.Touch(800, 500, fixture.clock.now);
  fixture.input.Move(100, 500, fixture.clock.now);
  fixture.input.Lift(500, 500, fixture.clock.now);
  fixture.RunFor(100'000);
  EXPECT_EQ(fixture.app.Viewer().Picture(), 2);
  fixture.display.busy = false;
  fixture.RunFor(100'000);
  // On the left third: Up, the picture before.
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

  // Without being told to, it reads nothing.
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
  // It does nothing with it unless asked to.
  EXPECT_EQ(fixture.storage.changes, 0);
  EXPECT_EQ(fixture.app.StorageChecker(), nullptr);
  EXPECT_EQ(fixture.app.BookChecker(), nullptr);

  AppFixture noCard;
  noCard.storage.present = false;
  noCard.app.Start();
  noCard.RunFor(5'100'000);
  EXPECT_NE(noCard.Metrics().find("storage_ok=0["), std::string::npos) << noCard.Metrics();
}

TEST(App, CanCheckStorageAtStartAndAtEachPressOfPower) {
  AppFixture fixture;
  fixture.app.CheckStorage();
  fixture.app.Start();
  ASSERT_NE(fixture.app.StorageChecker(), nullptr);
  EXPECT_EQ(fixture.app.StorageChecker()->CurrentState(), bn::reader::StorageCheck::State::kRunning);
  fixture.RunFor(15'000'000);
  EXPECT_EQ(fixture.app.StorageChecker()->CurrentState(), bn::reader::StorageCheck::State::kPassed);
  EXPECT_NE(fixture.Metrics().find("storage_check=1["), std::string::npos) << fixture.Metrics();
  const int changesInOneRun = fixture.storage.changes;
  EXPECT_GT(changesInOneRun, 64);
  EXPECT_FALSE(fixture.storage.Has("/biblionaut-check")) << "the check removes what it wrote";

  // Power runs it again.
  fixture.input.Press(bn::core::Button::kPower, fixture.clock.now);
  fixture.RunFor(100'000);
  EXPECT_EQ(fixture.app.StorageChecker()->CurrentState(), bn::reader::StorageCheck::State::kRunning);
  fixture.RunFor(15'000'000);
  EXPECT_EQ(fixture.app.StorageChecker()->CurrentState(), bn::reader::StorageCheck::State::kPassed);
  EXPECT_EQ(fixture.storage.changes, 2 * changesInOneRun);
}

TEST(App, LooksForACardAgainWhenPowerIsPressed) {
  AppFixture fixture;
  fixture.storage.present = false;
  fixture.app.CheckStorage();
  fixture.app.Start();
  fixture.RunFor(200'000);
  EXPECT_EQ(fixture.app.StorageChecker()->CurrentState(), bn::reader::StorageCheck::State::kIdle) << "no card to check";

  // Still no card: the check reports that.
  fixture.input.Press(bn::core::Button::kPower, fixture.clock.now);
  fixture.RunFor(200'000);
  EXPECT_EQ(fixture.app.StorageChecker()->CurrentState(), bn::reader::StorageCheck::State::kFailed);
  EXPECT_EQ(fixture.app.StorageChecker()->FailedStatus(), bn::core::StorageStatus::kAbsent);

  // A card goes in.
  fixture.storage.present = true;
  fixture.input.Press(bn::core::Button::kPower, fixture.clock.now);
  fixture.RunFor(15'000'000);
  EXPECT_EQ(fixture.app.StorageChecker()->CurrentState(), bn::reader::StorageCheck::State::kPassed);
  EXPECT_NE(fixture.Metrics().find("storage_ok=1["), std::string::npos) << fixture.Metrics();
}

TEST(App, FindsACardAgainThatWasTakenOutAndPutBack) {
  AppFixture fixture;
  fixture.app.CheckStorage();
  fixture.app.Start();
  fixture.RunFor(15'000'000);
  ASSERT_EQ(fixture.app.StorageChecker()->CurrentState(), bn::reader::StorageCheck::State::kPassed);

  // The card comes out: the check reports that there is none.
  fixture.storage.TakeOut();
  fixture.input.Press(bn::core::Button::kPower, fixture.clock.now);
  fixture.RunFor(200'000);
  EXPECT_EQ(fixture.app.StorageChecker()->CurrentState(), bn::reader::StorageCheck::State::kFailed);
  EXPECT_EQ(fixture.app.StorageChecker()->FailedStatus(), bn::core::StorageStatus::kAbsent);
  fixture.RunFor(5'100'000);
  EXPECT_NE(fixture.Metrics().find("storage_ok=0["), std::string::npos) << fixture.Metrics();

  // It goes back in.
  fixture.storage.PutBack();
  fixture.input.Press(bn::core::Button::kPower, fixture.clock.now);
  fixture.RunFor(15'000'000);
  EXPECT_EQ(fixture.app.StorageChecker()->CurrentState(), bn::reader::StorageCheck::State::kPassed);
  EXPECT_NE(fixture.Metrics().find("storage_ok=1["), std::string::npos) << fixture.Metrics();
}

TEST(App, CanReadTheBooksOnTheCardAtStartAndAtEachPressOfPower) {
  using BookState = bn::reader::BookCheck::State;
  AppFixture fixture;
  bn::test::ZipBuilder builder;
  builder.Add("mimetype", {'a', 'b', 'c'});
  builder.Add("OEBPS/chapter.xhtml", std::vector<std::uint8_t>(20'000, 'x'), {.deflate = true});
  fixture.storage.Put("/books/a.epub", builder.Finish());
  fixture.app.CheckBooks();
  fixture.app.Start();
  ASSERT_NE(fixture.app.BookChecker(), nullptr);
  EXPECT_EQ(fixture.app.BookChecker()->CurrentState(), BookState::kRunning);
  fixture.RunFor(5'100'000);
  EXPECT_EQ(fixture.app.BookChecker()->CurrentState(), BookState::kPassed);
  EXPECT_EQ(fixture.app.BookChecker()->Totals().bytesOut, 20'003u);
  EXPECT_NE(fixture.Metrics().find("book_check=1["), std::string::npos) << fixture.Metrics();
  EXPECT_EQ(fixture.storage.changes, 0) << "the check writes nothing";

  // The check sends what it found as text.
  const auto passedLines = [&fixture] {
    int count = 0;
    for (const StreamItem& item : fixture.ItemsOfType(FrameType::kText)) {
      count += item.Text() == "book check: passed. 1 book, 2 entries, 20003 bytes read from " +
                                  std::to_string(fixture.app.BookChecker()->Totals().bytesIn) + " in the files."
                   ? 1
                   : 0;
    }
    return count;
  };
  EXPECT_EQ(passedLines(), 1);

  // Power runs it again.
  const int opensInOneRun = fixture.storage.opens;
  EXPECT_EQ(opensInOneRun, 4) << "the check opens the book twice, for its directory and for its entries, to find its "
                                 "package, and twice again to read it";
  fixture.input.Press(bn::core::Button::kPower, fixture.clock.now);
  fixture.RunFor(200'000);
  EXPECT_EQ(fixture.app.BookChecker()->CurrentState(), BookState::kPassed);
  EXPECT_EQ(fixture.storage.opens, 2 * opensInOneRun);
  EXPECT_EQ(passedLines(), 2);
}

TEST(App, LooksForACardAgainBeforeReadingTheBooksWhenPowerIsPressed) {
  using BookState = bn::reader::BookCheck::State;
  AppFixture fixture;
  bn::test::ZipBuilder builder;
  builder.Add("mimetype", {'a', 'b', 'c'});
  fixture.storage.Put("/books/a.epub", builder.Finish());
  fixture.storage.present = false;
  fixture.app.CheckBooks();
  fixture.app.Start();
  fixture.RunFor(200'000);
  EXPECT_EQ(fixture.app.BookChecker()->CurrentState(), BookState::kIdle) << "no card to read from";

  // Still no card: the check reports that.
  fixture.input.Press(bn::core::Button::kPower, fixture.clock.now);
  fixture.RunFor(200'000);
  EXPECT_EQ(fixture.app.BookChecker()->CurrentState(), BookState::kFailed);

  // A card goes in.
  fixture.storage.present = true;
  fixture.input.Press(bn::core::Button::kPower, fixture.clock.now);
  fixture.RunFor(200'000);
  EXPECT_EQ(fixture.app.BookChecker()->CurrentState(), BookState::kPassed);
  EXPECT_EQ(fixture.app.BookChecker()->Books(), 1u);
}

TEST(App, CanTimeTheLayoutCodeAtStartAndAtEachPressOfPower) {
  using LayoutState = bn::reader::LayoutCheck::State;
  AppFixture fixture;
  const std::string text = "The lamp was lit before anyone had asked for it.\n\nAnd the harbour went on.\n";
  fixture.storage.Put(std::string(bn::reader::LayoutCheck::kTextPath), {text.begin(), text.end()});
  fixture.app.CheckLayout();
  fixture.app.Start();
  ASSERT_NE(fixture.app.LayoutChecker(), nullptr);
  EXPECT_EQ(fixture.app.LayoutChecker()->CurrentState(), LayoutState::kRunning);
  EXPECT_FALSE(fixture.app.Idle()) << "the check is running";
  fixture.RunFor(5'100'000);
  EXPECT_EQ(fixture.app.LayoutChecker()->CurrentState(), LayoutState::kPassed);
  EXPECT_TRUE(fixture.app.Idle());
  EXPECT_EQ(fixture.app.LayoutChecker()->PassFigures(0).paragraphs, 2U);
  // With no table on the card, the application passes the check American
  // English's table.
  EXPECT_TRUE(fixture.app.LayoutChecker()->HyphenatingBuiltIn());
  EXPECT_EQ(fixture.app.LayoutChecker()->Passes(), 3U);
  EXPECT_NE(fixture.Metrics().find("layout_check=1["), std::string::npos) << fixture.Metrics();
  EXPECT_EQ(fixture.storage.changes, 0) << "the check writes nothing";

  const auto passedLines = [&fixture] {
    int count = 0;
    for (const StreamItem& item : fixture.ItemsOfType(FrameType::kText)) {
      count += item.Text() == "layout check: passed." ? 1 : 0;
    }
    return count;
  };
  EXPECT_EQ(passedLines(), 1);

  // Power runs it again.
  fixture.input.Press(bn::core::Button::kPower, fixture.clock.now);
  fixture.RunFor(200'000);
  EXPECT_EQ(fixture.app.LayoutChecker()->CurrentState(), LayoutState::kPassed);
  EXPECT_EQ(passedLines(), 2);
}

TEST(App, CanLayOutTheBundlesOnTheCardInPagesAtStartAndAtEachPressOfPower) {
  using PagesState = bn::reader::PagesCheck::State;
  AppFixture fixture;
  // The test writes the card before the application looks for it.
  ASSERT_EQ(fixture.storage.Start(), bn::core::StorageStatus::kOk);
  bn::test::PutBundle(fixture.storage, std::string(bn::reader::PagesCheck::kFolder) + "/a.bundle",
                      {bn::test::MadeUpChapter(1, 12)});
  const int changesBefore = fixture.storage.changes;
  fixture.app.CheckPages();
  fixture.app.Start();
  ASSERT_NE(fixture.app.PagesChecker(), nullptr);
  EXPECT_EQ(fixture.app.PagesChecker()->CurrentState(), PagesState::kRunning);
  EXPECT_FALSE(fixture.app.Idle()) << "the check is running";
  fixture.RunFor(5'100'000);
  EXPECT_EQ(fixture.app.PagesChecker()->CurrentState(), PagesState::kPassed);
  EXPECT_TRUE(fixture.app.Idle());
  EXPECT_EQ(fixture.app.PagesChecker()->Bundles(), 1U);
  EXPECT_EQ(fixture.app.PagesChecker()->Totals().blocks, 12U);
  // The application passes the check American English's table.
  EXPECT_TRUE(fixture.app.PagesChecker()->Hyphenating());
  EXPECT_NE(fixture.Metrics().find("pages_check=1["), std::string::npos) << fixture.Metrics();
  EXPECT_EQ(fixture.storage.changes, changesBefore) << "the check writes nothing";

  const auto passedLines = [&fixture] {
    int count = 0;
    for (const StreamItem& item : fixture.ItemsOfType(FrameType::kText)) {
      count += item.Text() == "pages check: passed." ? 1 : 0;
    }
    return count;
  };
  EXPECT_EQ(passedLines(), 1);

  // Power runs it again.
  fixture.input.Press(bn::core::Button::kPower, fixture.clock.now);
  fixture.RunFor(5'100'000);
  EXPECT_EQ(fixture.app.PagesChecker()->CurrentState(), PagesState::kPassed);
  EXPECT_EQ(passedLines(), 2);
}

TEST(App, CanImportTheBooksOnTheCardAtStartAndAtEachPressOfPower) {
  using ImportState = bn::reader::ImportCheck::State;
  AppFixture fixture;
  fixture.storage.Put("/books/a.epub", bn::test::Epub(bn::test::BookOfEveryKind()));
  fixture.app.CheckImport();
  fixture.app.Start();
  ASSERT_NE(fixture.app.ImportChecker(), nullptr);
  EXPECT_EQ(fixture.app.ImportChecker()->CurrentState(), ImportState::kRunning);
  EXPECT_EQ(fixture.app.ImportChecker()->Folder(), bn::reader::ImportCheck::kFolder);
  fixture.RunFor(5'100'000);
  EXPECT_EQ(fixture.app.ImportChecker()->CurrentState(), ImportState::kPassed);
  EXPECT_EQ(fixture.app.ImportChecker()->Books(), 1U);
  EXPECT_EQ(fixture.app.ImportChecker()->Totals().documents, 5U);
  EXPECT_NE(fixture.Metrics().find("import_check=1["), std::string::npos) << fixture.Metrics();
  // It writes the book's bundle to the card.
  ASSERT_TRUE(fixture.storage.Has(std::string(bn::reader::ImportCheck::kFolder) + "/" +
                                  bn::reader::BundleName("/books/a.epub")));
  const std::vector<std::uint8_t> first = fixture.storage.Contents(std::string(bn::reader::ImportCheck::kFolder) + "/" +
                                                                   bn::reader::BundleName("/books/a.epub"));

  const auto passedLines = [&fixture] {
    int count = 0;
    for (const StreamItem& item : fixture.ItemsOfType(FrameType::kText)) {
      count += item.Text() == "import check: passed." ? 1 : 0;
    }
    return count;
  };
  EXPECT_EQ(passedLines(), 1);

  // Power runs it again, and the check makes the same bundle.
  fixture.input.Press(bn::core::Button::kPower, fixture.clock.now);
  fixture.RunFor(5'100'000);
  EXPECT_EQ(fixture.app.ImportChecker()->CurrentState(), ImportState::kPassed);
  EXPECT_EQ(passedLines(), 2);
  EXPECT_EQ(fixture.storage.Contents(std::string(bn::reader::ImportCheck::kFolder) + "/" +
                                     bn::reader::BundleName("/books/a.epub")),
            first);
}

TEST(App, SetsTheImportChecksBudgetFromTheMemoryTheDeviceHas) {
  const auto firstLine = [](std::size_t psram) {
    AppFixture fixture{psram};
    fixture.storage.Put("/books/a.epub", bn::test::Epub(bn::test::BookOfEveryKind()));
    fixture.app.CheckImport();
    fixture.app.Start();
    fixture.RunFor(5'100'000);
    for (const StreamItem& item : fixture.ItemsOfType(FrameType::kText)) {
      if (item.Text().starts_with("import check: builds a bundle in ")) {
        return item.Text();
      }
    }
    return std::string();
  };
  const std::string without = firstLine(0);
  EXPECT_TRUE(without.ends_with("the parser has 24576 bytes, the table of rules 24576, the package reader 24576."))
      << without;
  const std::string with = firstLine(8388608);
  EXPECT_TRUE(with.ends_with("the parser has 65536 bytes, the table of rules 65536, the package reader 131072."))
      << with;
}

TEST(App, MakesTheBundlesOfImportedBooksInTheGivenFolder) {
  AppFixture fixture;
  fixture.storage.Put("/books/a.epub", bn::test::Epub(bn::test::BookOfEveryKind()));
  fixture.app.CheckImport(bn::reader::kBundleFolder);
  fixture.app.Start();
  ASSERT_NE(fixture.app.ImportChecker(), nullptr);
  EXPECT_EQ(fixture.app.ImportChecker()->Folder(), bn::reader::kBundleFolder);
  fixture.RunFor(5'100'000);
  EXPECT_EQ(fixture.app.ImportChecker()->CurrentState(), bn::reader::ImportCheck::State::kPassed);
  EXPECT_TRUE(
      fixture.storage.Has(std::string(bn::reader::kBundleFolder) + "/" + bn::reader::BundleName("/books/a.epub")));
  EXPECT_FALSE(fixture.storage.Has("/imported"));
}

TEST(App, PutsTheDeviceToSleepWhenPowerIsHeldAndNotWhenItIsPressed) {
  using Op = bn::test::FakeDisplay::Op;
  AppFixture fixture;
  fixture.display.present = true;
  fixture.power.canSleep = true;
  fixture.app.Start();
  fixture.RunFor(100'000);
  fixture.display.busy = false;
  fixture.RunFor(100'000);

  // A press, released before it is a hold, as a bump of the button would be.
  fixture.input.Press(bn::core::Button::kPower, fixture.clock.now);
  fixture.input.Release(bn::core::Button::kPower, fixture.clock.now + 100'000);
  fixture.RunFor(200'000);
  EXPECT_EQ(fixture.display.Count(Op::kPowerOff), 0u);
  EXPECT_EQ(fixture.power.sleeps, 0);
  EXPECT_FALSE(fixture.app.Asleep());

  fixture.input.PressAndHold(bn::core::Button::kPower, fixture.clock.now);
  fixture.RunFor(50'000);
  // The panel's voltages are on after the first picture, so the application
  // turns them off first.
  EXPECT_EQ(fixture.display.Count(Op::kPowerOff), 1u);
  EXPECT_EQ(fixture.power.sleeps, 0);
  EXPECT_FALSE(fixture.app.Asleep());
  EXPECT_FALSE(fixture.app.Idle()) << "going to sleep is pending work";

  fixture.display.busy = false;
  fixture.RunFor(50'000);
  EXPECT_EQ(fixture.display.Count(Op::kSleep), 1u);
  EXPECT_EQ(fixture.app.Viewer().CurrentState(), bn::reader::PatternViewer::State::kAsleep);
  EXPECT_EQ(fixture.power.sleeps, 1);
  EXPECT_TRUE(fixture.app.Asleep());
  EXPECT_TRUE(fixture.app.Idle());
  // The application sent the trace before it slept, and the trace includes the
  // time from the press to sleep.
  int traced = 0;
  for (const auto& [id, arg] : fixture.TraceRecords()) {
    traced += id == std::to_underlying(bn::reader::kSpanPressToSleep) ? 1 : 0;
  }
  EXPECT_EQ(traced, 1);

  // Its run is over: nothing more happens.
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

// In these tests the book viewer has no panel, so it fails at its start and
// from then on waits for nothing (BookViewer::Idle()): whether the
// application is idle then depends on the application alone.

TEST(App, AsksTheDeviceToSleepLightlyWhileTheBookViewerWaits) {
  AppFixture fixture;
  ASSERT_TRUE(fixture.app.ViewBook());
  fixture.app.Start();
  EXPECT_EQ(fixture.power.modesAsked, std::vector<bn::core::PowerMode>{bn::core::PowerMode::kLightSleep});
  EXPECT_TRUE(fixture.app.SleepsLightly());
  EXPECT_EQ(fixture.power.starts, 1) << "the port reads USB power once it has started";
  EXPECT_EQ(fixture.Texts("power: "),
            std::vector<std::string>{"power: the device sleeps lightly while the book viewer waits for a press, "
                                     "except on USB power and in the first minute"});
}

TEST(App, KeepsTheDeviceAwakeOnUsbPowerAndInTheFirstMinute) {
  AppFixture fixture;
  fixture.power.external = false;
  ASSERT_TRUE(fixture.app.ViewBook());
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
  ASSERT_TRUE(fixture.app.ViewBook());
  fixture.app.Start();
  EXPECT_FALSE(fixture.app.SleepsLightly());
  EXPECT_EQ(fixture.power.starts, 0) << "nothing needs the port";
  fixture.RunFor(bn::reader::App::kSleepLogIntervalUs + 1'000'000);
  EXPECT_EQ(fixture.Texts("power: "),
            std::vector<std::string>{"power: the device stays awake while the book viewer waits for a press"});
}

TEST(App, LogsTheLightSleepDoneEachMinute) {
  AppFixture fixture;
  ASSERT_TRUE(fixture.app.ViewBook());
  fixture.app.Start();
  fixture.power.sleeping = {.asleepUs = 45'500'000, .sleeps = 1500};
  fixture.RunFor(bn::reader::App::kSleepLogIntervalUs);
  fixture.power.sleeping = {.asleepUs = 46'600'000, .sleeps = 1501};
  fixture.RunFor(bn::reader::App::kSleepLogIntervalUs);
  // A minute with no sleep, as on USB power, logs nothing.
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

TEST(App, LeavesThePowerButtonToTheChecksWhenThereAreAny) {
  AppFixture fixture;
  fixture.power.canSleep = true;
  fixture.app.CheckStorage();
  fixture.app.Start();
  fixture.RunFor(15'000'000);
  ASSERT_EQ(fixture.app.StorageChecker()->CurrentState(), bn::reader::StorageCheck::State::kPassed);

  // The press runs the checks again, and the hold puts nothing to sleep.
  fixture.input.PressAndHold(bn::core::Button::kPower, fixture.clock.now);
  fixture.RunFor(100'000);
  EXPECT_EQ(fixture.app.StorageChecker()->CurrentState(), bn::reader::StorageCheck::State::kRunning);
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

TEST(App, TickSendsTheStartSpanAndAHeartbeatEverySecond) {
  AppFixture fixture;
  fixture.app.Start();
  fixture.RunFor(3'500'000);

  // Start, getting storage ready, then the heartbeats.
  const auto records = fixture.TraceRecords();
  ASSERT_EQ(records.size(), 5u);
  EXPECT_EQ(records[0].first, kStartId);
  EXPECT_EQ(records[1].first, std::to_underlying(bn::reader::kSpanStorageStart));
  EXPECT_EQ(records[2], (std::pair<std::uint16_t, std::uint32_t>{kHeartbeatId, 1}));
  EXPECT_EQ(records[3], (std::pair<std::uint16_t, std::uint32_t>{kHeartbeatId, 2}));
  EXPECT_EQ(records[4], (std::pair<std::uint16_t, std::uint32_t>{kHeartbeatId, 3}));
}

TEST(App, SendsMetricsEveryFiveSeconds) {
  AppFixture fixture;
  fixture.app.Start();
  fixture.RunFor(4'900'000);
  EXPECT_TRUE(fixture.ItemsOfType(FrameType::kMetrics).empty());

  fixture.RunFor(5'200'000);
  const auto metrics = fixture.ItemsOfType(FrameType::kMetrics);
  ASSERT_FALSE(metrics.empty());
  // Two reports; each may span more than one frame, all with the same time.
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

  // The fifth heartbeat, the memory sample and the first metrics report fall
  // in the same tick. The trace records happened first and must arrive first.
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
      idsBefore.push_back(bn::core::LoadLe16(payload.subspan(at + 12).first<2>()));
      argsBefore.push_back(bn::core::LoadLe32(payload.subspan(at + 8).first<4>()));
    }
  }
  // Start, storage, heartbeats 1 to 5, then the memory sample.
  ASSERT_EQ(idsBefore.size(), 8u);
  EXPECT_EQ(idsBefore[6], kHeartbeatId);
  EXPECT_EQ(argsBefore[6], 5u);
  EXPECT_EQ(idsBefore[7], std::to_underlying(bn::reader::kSpanSampleMemory));
}

TEST(App, KeepsTraceWhileTheSerialLineIsBlockedAndSendsItLater) {
  AppFixture fixture;
  fixture.app.Start();
  fixture.sink.full = true;
  fixture.RunFor(3'200'000);
  EXPECT_TRUE(fixture.ItemsOfType(FrameType::kTrace).empty());

  fixture.sink.full = false;
  fixture.app.Flush();
  const auto records = fixture.TraceRecords();
  ASSERT_EQ(records.size(), 5u);
  EXPECT_EQ(records[0].first, kStartId);
  EXPECT_EQ(records[4], (std::pair<std::uint16_t, std::uint32_t>{kHeartbeatId, 3}));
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

  // A check at work keeps it from being idle.
  AppFixture checking;
  checking.app.CheckStorage();
  checking.app.Start();
  EXPECT_FALSE(checking.app.Idle());
  checking.RunFor(5'000'000, 10'000);  // One piece of the check per turn.
  ASSERT_NE(checking.app.StorageChecker(), nullptr);
  ASSERT_EQ(checking.app.StorageChecker()->CurrentState(), bn::reader::StorageCheck::State::kPassed);
  EXPECT_TRUE(checking.app.Idle());

  // With a viewer in place of the test pattern, the application is never idle:
  // a viewer does not report when the panel is at rest.
  AppFixture viewing;
  viewing.display.present = true;
  viewing.app.ViewDrawings(bn::reader::DrawingViewer::kFolder);
  viewing.app.Start();
  viewing.display.busy = false;
  viewing.RunFor(2'000'000);
  EXPECT_FALSE(viewing.app.Idle());

  // Once the device is asleep, the application never does anything more,
  // whichever screen had the panel.
  AppFixture slept;  // The panel cannot be set up.
  slept.power.canSleep = true;
  slept.app.ViewDrawings(bn::reader::DrawingViewer::kFolder);
  slept.app.Start();
  slept.RunFor(100'000);
  EXPECT_FALSE(slept.app.Idle());
  slept.input.PressAndHold(bn::core::Button::kPower, slept.clock.now);
  slept.RunFor(100'000);
  ASSERT_TRUE(slept.app.Asleep());
  EXPECT_TRUE(slept.app.Idle());

  // A crash report that the application cannot send, because nothing is
  // listening on the serial line, does not keep it from being idle: if it did,
  // a device on its battery would never rest.
  AppFixture crashed;
  crashed.crash.report = bn::test::SampleCrashReport();
  crashed.crash.hasReport = true;
  crashed.sink.full = true;
  crashed.app.Start();
  crashed.RunFor(200'000);
  EXPECT_TRUE(crashed.app.Idle());
  // The application still sends it once something listens.
  crashed.sink.full = false;
  crashed.RunFor(2'000'000);
  EXPECT_EQ(crashed.CrashBytes().size(), bn::core::EncodedCrashReportSize(crashed.crash.report));
}

TEST(App, CanRecordTheBatteryAndPassesEveryButtonEventToThePowerCheck) {
  AppFixture fixture;
  fixture.power.external = false;
  fixture.power.canSleep = true;
  fixture.app.CheckPower({.mode = bn::core::PowerMode::kLightSleep, .awakeAtStartUs = 1'000'000});
  ASSERT_NE(fixture.app.PowerChecker(), nullptr);
  fixture.app.Start();
  EXPECT_EQ(fixture.power.modesAsked, std::vector<bn::core::PowerMode>{bn::core::PowerMode::kLightSleep});
  EXPECT_EQ(fixture.app.PowerChecker()->FileNumber(), 1U);
  // The check keeps the device awake at first, and then releases it.
  EXPECT_FALSE(fixture.app.Idle());
  fixture.RunFor(1'100'000);
  EXPECT_TRUE(fixture.app.Idle());

  fixture.input.Press(bn::core::Button::kLeft, fixture.clock.now);
  fixture.app.Tick();
  const bn::test::FakeStorage::Bytes& file = fixture.storage.Contents("/biblionaut-power/0001.log");
  const std::string text(file.begin(), file.end());
  EXPECT_NE(text.find(" press left, received by the loop "), std::string::npos) << text;

  // A press of Power does not start the record again, and does not put the
  // device to sleep even though it could sleep: the button belongs to the
  // checks.
  fixture.input.Press(bn::core::Button::kPower, fixture.clock.now);
  fixture.app.Tick();
  EXPECT_EQ(fixture.app.PowerChecker()->FileNumber(), 1U);
  EXPECT_EQ(fixture.power.starts, 1);
  fixture.RunFor(200'000);
  EXPECT_EQ(fixture.power.sleeps, 0);
  EXPECT_FALSE(fixture.app.Asleep());

  // With no card the check still runs, and reports what it finds on the stream.
  AppFixture noCard;
  noCard.storage.present = false;
  noCard.app.CheckPower({});
  noCard.app.Start();
  ASSERT_NE(noCard.app.PowerChecker(), nullptr);
  EXPECT_EQ(noCard.app.PowerChecker()->CurrentState(), bn::reader::PowerCheck::State::kRunning);
  EXPECT_EQ(noCard.app.PowerChecker()->FileNumber(), 0U);
  EXPECT_EQ(noCard.power.starts, 1);

  // Unless asked to, the application keeps no record.
  AppFixture plain;
  plain.app.Start();
  plain.RunFor(1'000'000);
  EXPECT_EQ(plain.app.PowerChecker(), nullptr);
  EXPECT_EQ(plain.power.starts, 0);
  EXPECT_EQ(plain.storage.entries.count("/biblionaut-power"), 0U);
}

TEST(App, KeepsEachCheckInASlotOfItsOwn) {
  // With all of them requested at once, which no build does, the application
  // begins each one: none has taken the place of another among its checks.
  AppFixture fixture;
  fixture.app.CheckStorage();
  fixture.app.CheckBooks();
  fixture.app.CheckLayout();
  fixture.app.CheckPages();
  fixture.app.CheckPower({});
  fixture.app.Start();
  fixture.RunFor(100'000, 10'000);
  ASSERT_NE(fixture.app.StorageChecker(), nullptr);
  ASSERT_NE(fixture.app.BookChecker(), nullptr);
  ASSERT_NE(fixture.app.LayoutChecker(), nullptr);
  ASSERT_NE(fixture.app.PagesChecker(), nullptr);
  ASSERT_NE(fixture.app.PowerChecker(), nullptr);
  EXPECT_NE(fixture.app.StorageChecker()->CurrentState(), bn::reader::StorageCheck::State::kIdle);
  EXPECT_NE(fixture.app.BookChecker()->CurrentState(), bn::reader::BookCheck::State::kIdle);
  EXPECT_NE(fixture.app.LayoutChecker()->CurrentState(), bn::reader::LayoutCheck::State::kIdle);
  EXPECT_NE(fixture.app.PagesChecker()->CurrentState(), bn::reader::PagesCheck::State::kIdle);
  EXPECT_EQ(fixture.app.PowerChecker()->CurrentState(), bn::reader::PowerCheck::State::kRunning);
}

// The lines the application logged about the battery.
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

  // A minute later, 10 mAh more counted out: one percent less.
  fixture.power.current = CountedOut(510);
  fixture.RunFor(30'000'000);
  EXPECT_EQ(fixture.power.currentReads, 1);
  fixture.RunFor(30'000'000);
  EXPECT_EQ(fixture.power.currentReads, 2);
  // The same level again: nothing more to log.
  fixture.RunFor(60'000'000);
  EXPECT_EQ(fixture.power.currentReads, 3);
  std::vector<std::string> lines = BatteryLines(fixture);
  ASSERT_EQ(lines.size(), 2u);
  EXPECT_EQ(lines[1],
            "battery: 69 percent, from the voltage at the start; 310 mAh used since full; a count of 510 mAh, "
            "4070 mV; the gauge reports 33 percent");

  // Charged: full, and counted from there.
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

TEST(App, LeavesTheBatteryAloneOnADeviceWhosePortDoesNotKnowIt) {
  AppFixture fixture;
  fixture.power.current = CountedOut(500);
  fixture.app.Start();
  fixture.RunFor(180'000'000, 1'000'000);
  EXPECT_EQ(fixture.power.starts, 0);
  EXPECT_EQ(fixture.power.currentReads, 0);
  EXPECT_TRUE(BatteryLines(fixture).empty());
  EXPECT_EQ(fixture.app.Battery().Percent(), std::nullopt);
}

TEST(App, DefaultServicesUseTheLinkedHardwarePort) {
  const bn::reader::Services services = bn::reader::DefaultServices();
  const std::uint64_t first = services.clock.NowUs();
  const std::uint64_t second = services.clock.NowUs();
  EXPECT_GE(second, first);
  EXPECT_TRUE(services.serial.Write({}));
  services.traceSync.Lock();
  services.traceSync.Unlock();
  // The desktop port has no fixed heap or task stacks to report on.
  EXPECT_FALSE(services.memory.Heap().has_value());
  EXPECT_FALSE(services.memory.Psram().has_value());
  EXPECT_FALSE(services.memory.StackHeadroom().has_value());
  // And, unless asked to invent one, no crash to report.
  EXPECT_EQ(services.crash.Saved(), nullptr);
  // Its panel is a simulation of the X4's.
  EXPECT_EQ(services.display.Size().width, 800u);
  // And it can sleep, in its way: the desktop application ends the run.
  EXPECT_TRUE(services.power.CanSleep());
  EXPECT_EQ(services.display.Size().height, 480u);
  // And nobody is pressing its buttons, unless a script says so.
  bn::core::InputEvent event{};
  EXPECT_TRUE(services.input.Start());
  EXPECT_FALSE(services.input.Next(event));
}

TEST(Version, IsNotEmpty) { EXPECT_GT(std::strlen(bn::reader::Version()), 0u); }

TEST(App, ViewsBooksWithTheJustificationItIsGivenAndRejectsAnUnknownOne) {
  for (const auto& [name, justification] :
       {std::pair<std::string_view, bn::layout::Justification>{"", bn::layout::Justification::kRagged},
        {"ragged", bn::layout::Justification::kRagged},
        {"book", bn::layout::Justification::kAsTheBook},
        {"justified", bn::layout::Justification::kJustified}}) {
    AppFixture fixture;
    ASSERT_TRUE(fixture.app.ViewBook(false, name)) << name;
    ASSERT_NE(fixture.app.BooksViewer(), nullptr) << name;
    EXPECT_EQ(fixture.app.BooksViewer()->Justification(), justification) << name;
  }
  AppFixture fixture;
  EXPECT_FALSE(fixture.app.ViewBook(false, "sideways"));
  EXPECT_EQ(fixture.app.BooksViewer(), nullptr);
}

TEST(App, ViewsBooksWithTheDefaultMarginUnlessItIsGivenAnother) {
  {
    AppFixture fixture;
    ASSERT_TRUE(fixture.app.ViewBook());
    ASSERT_NE(fixture.app.BooksViewer(), nullptr);
    EXPECT_EQ(fixture.app.BooksViewer()->Margin(), 8);
  }
  AppFixture fixture;
  ASSERT_TRUE(fixture.app.ViewBook(false, {}, 30));
  ASSERT_NE(fixture.app.BooksViewer(), nullptr);
  EXPECT_EQ(fixture.app.BooksViewer()->Margin(), 30);
}

}  // namespace
