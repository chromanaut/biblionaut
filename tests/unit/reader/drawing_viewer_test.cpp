#include "reader/drawing_viewer.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "display_fakes.h"
#include "gif_builder.h"
#include "hw/plane_controller.h"
#include "hw/plane_panel.h"
#include "jpeg_builder.h"
#include "picture_files.h"
#include "png_builder.h"
#include "storage_fakes.h"
#include "stream_fakes.h"
#include "trace_fakes.h"

namespace {

using bn::core::InputEvent;
using bn::core::InputEventKind;
using bn::reader::DrawingViewer;
using bn::test::FakeDisplay;
using Op = FakeDisplay::Op;
using State = DrawingViewer::State;

// A clock that advances a little each time code reads it, so that everything
// timed takes some time.
class SteppingClock final : public bn::core::Clock {
 public:
  std::uint64_t NowUs() noexcept override {
    now += step;
    return now;
  }
  std::uint64_t now = 0;
  std::uint64_t step = 10;
};

// The writes that the panel received for the first refresh, in order, leaving
// out what the panel writes after that refresh, such as the old-image plane
// again once the voltages are off.
std::vector<FakeDisplay::Call> Writes(const FakeDisplay& display) {
  std::vector<FakeDisplay::Call> writes;
  for (const FakeDisplay::Call& call : display.calls) {
    if (call.op == Op::kRefresh) {
      break;
    }
    if (call.op == Op::kWrite) {
      writes.push_back(call);
    }
  }
  return writes;
}

// A drawing `width` by `height` holding `body`.
std::string Svg(int width, int height, const std::string& body) {
  return "<svg xmlns='http://www.w3.org/2000/svg' width='" + std::to_string(width) + "' height='" +
         std::to_string(height) + "'>" + body + "</svg>";
}

struct Fixture {
  Fixture() {
    display.present = true;
    display.Resize({.width = 40, .height = 24});
  }

  void Put(const std::string& name, const std::string& contents) {
    storage.Put("/drawings/" + name, {contents.begin(), contents.end()});
  }
  void Start(bool tour = false) {
    ASSERT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
    viewer = std::make_unique<DrawingViewer>(planes, clock, storage, stream, DrawingViewer::kFolder);
    if (tour) {
      viewer->Tour();
    }
    viewer->Start();
  }
  // Runs turns of the loop until the panel has shown something and finished
  // with it, and nothing more remains to draw; the panel finishes each request
  // at once. Returns the turns it took.
  int Settle(int most = 100000) {
    // Count quiet turns within this settling, not since the last one.
    quietTurns_ = 0;
    lastCalls_ = display.calls.size();
    for (int turn = 0; turn < most; ++turn) {
      display.busy = false;
      const std::size_t calls = display.calls.size();
      viewer->Tick();
      if (display.calls.size() == calls && !display.busy && viewer->CurrentState() != State::kReady) {
        return turn;
      }
      if (display.calls.size() == calls && !display.busy && turn > 2 && Quiet()) {
        return turn;
      }
    }
    ADD_FAILURE() << "never settled";
    return most;
  }
  // The viewer requested nothing of the panel in the last few turns.
  bool Quiet() {
    quietTurns_ = display.calls.size() == lastCalls_ ? quietTurns_ + 1 : 0;
    lastCalls_ = display.calls.size();
    return quietTurns_ > 50;
  }
  void Press(bn::core::Button button) {
    viewer->OnInput(InputEvent{.timeUs = clock.now, .button = button, .kind = InputEventKind::kPress});
  }
  // Whether the pixel at (x, y) of what the panel shows is black.
  bool Black(std::size_t x, std::size_t y) const {
    const std::size_t rowBytes = display.size.RowBytes();
    return (display.shown[(y * rowBytes) + (x / 8)] & (0x80U >> (x % 8))) == 0;
  }
  std::size_t BlackCount() const {
    std::size_t count = 0;
    for (std::size_t y = 0; y < display.size.height; ++y) {
      for (std::size_t x = 0; x < display.size.width; ++x) {
        count += Black(x, y) ? 1 : 0;
      }
    }
    return count;
  }
  // The lines of log text the viewer sent: those that report the outcome of
  // each drawing, those that report where its time went, or those that report
  // what the cache did.
  enum class Kind : std::uint8_t { kWhat, kTimed, kCache };
  std::vector<std::string> LinesOf(Kind kind) const {
    std::vector<std::string> lines;
    for (const bn::test::StreamItem& item : bn::test::ParseStream(sink.received)) {
      if (!item.isFrame || item.type != bn::core::FrameType::kText) {
        continue;
      }
      const std::string text = item.Text();
      const Kind found = text.find(" timed: ") != std::string::npos   ? Kind::kTimed
                         : text.find(" cache: ") != std::string::npos ? Kind::kCache
                                                                      : Kind::kWhat;
      if (found == kind) {
        lines.push_back(text);
      }
    }
    return lines;
  }
  std::vector<std::string> Lines(bool timed = false) const { return LinesOf(timed ? Kind::kTimed : Kind::kWhat); }
  std::vector<std::string> CacheLines() const { return LinesOf(Kind::kCache); }
  std::vector<bn::core::RefreshMode> Refreshes() const {
    std::vector<bn::core::RefreshMode> modes;
    for (const FakeDisplay::Call& call : display.calls) {
      if (call.op == Op::kRefresh) {
        modes.push_back(call.mode);
      }
    }
    return modes;
  }

  bn::test::TraceFixture<64> trace;
  bn::test::FakeSink sink;
  bn::core::TraceStream stream{trace.tracer, sink};
  bn::test::FakeStorage storage;
  SteppingClock clock;
  FakeDisplay display;
  bn::hw::PlanePanel planes{display, clock};
  std::unique_ptr<DrawingViewer> viewer;

 private:
  std::size_t lastCalls_ = 0;
  int quietTurns_ = 0;
};

TEST(DrawingViewer, ShowsTheDrawingsInItsFolderInTheOrderOfTheirNames) {
  Fixture fixture;
  fixture.Put("b.svg", Svg(40, 24, "<rect width='40' height='24'/>"));
  fixture.Put("a.SVG", Svg(40, 24, ""));
  fixture.Put("notes.txt", "Not a drawing.");
  fixture.Put("inner/c.svg", Svg(40, 24, ""));
  // Hidden, as the files that a Mac writes beside each file it copies to a card
  // are.
  fixture.Put("._b.svg", "Not a drawing.");
  fixture.Put(".d.png", "Not a picture.");
  fixture.Start();
  ASSERT_EQ(fixture.viewer->CurrentState(), State::kReady);
  EXPECT_EQ(fixture.viewer->Drawings(), 2U);
  fixture.Settle();
  ASSERT_EQ(fixture.viewer->Shown(), 1U);
  ASSERT_FALSE(fixture.Lines().empty());
  EXPECT_NE(fixture.Lines().back().find("drawing 1 of 2: a.SVG, ok"), std::string::npos) << fixture.Lines().back();
  // The viewer shows the first with a full refresh, and then switches the
  // panel's voltages off.
  ASSERT_EQ(fixture.Refreshes(), std::vector<bn::core::RefreshMode>{bn::core::RefreshMode::kFull});
  EXPECT_EQ(fixture.BlackCount(), 0U);
  fixture.Press(bn::core::Button::kDown);
  fixture.Settle();
  EXPECT_EQ(fixture.BlackCount(), 40U * 24U);
  EXPECT_EQ(fixture.viewer->Current(), 1U);
}

TEST(DrawingViewer, ListsInTurnsAndAppliesPressesToTheSortedList) {
  Fixture fixture;
  fixture.Put("a.svg", Svg(40, 24, ""));
  fixture.Put("b.svg", Svg(40, 24, ""));
  fixture.Put("c.svg", Svg(40, 24, ""));
  for (int i = 0; i < 32; ++i) {
    fixture.Put("b" + std::to_string(i) + ".txt", "");
  }
  fixture.storage.listBackwards = true;
  fixture.storage.failListingAfter = 40;
  fixture.Start();
  EXPECT_EQ(fixture.storage.failListingAfter, 24);
  EXPECT_TRUE(fixture.viewer->WorkWaiting());
  EXPECT_EQ(fixture.viewer->Drawings(), 0U);
  EXPECT_EQ(fixture.storage.directoryCloses, 0);

  fixture.Press(bn::core::Button::kLeft);
  const auto step = fixture.clock.step;
  fixture.clock.step = DrawingViewer::kSliceUs;
  fixture.viewer->Tick();
  fixture.clock.step = step;
  EXPECT_EQ(fixture.storage.failListingAfter, 23);
  EXPECT_EQ(fixture.viewer->Drawings(), 0U);
  fixture.Settle();
  EXPECT_EQ(fixture.storage.directoryCloses, 1);
  EXPECT_EQ(fixture.viewer->Drawings(), 3U);
  EXPECT_EQ(fixture.viewer->Current(), 2U);
  ASSERT_FALSE(fixture.Lines().empty());
  EXPECT_NE(fixture.Lines().back().find("drawing 3 of 3: c.svg, ok"), std::string::npos);
  EXPECT_EQ(fixture.Refreshes(), std::vector<bn::core::RefreshMode>{bn::core::RefreshMode::kFull});
}

TEST(DrawingViewer, DiscardsTheListingWhenOpeningOrReadingTheFolderFails) {
  for (const int entries : {-1, 0, 1}) {
    Fixture fixture;
    fixture.Put("a.svg", Svg(40, 24, ""));
    fixture.Put("b.svg", Svg(40, 24, ""));
    fixture.storage.failListing = entries < 0;
    fixture.storage.failListingAfter = entries;
    fixture.Start();
    fixture.Settle();
    EXPECT_EQ(fixture.viewer->Drawings(), 0U);
    EXPECT_EQ(fixture.storage.directoryCloses, entries < 0 ? 0 : 1);
    EXPECT_TRUE(fixture.Refreshes().empty());
    EXPECT_FALSE(fixture.viewer->WorkWaiting());
    ASSERT_FALSE(fixture.Lines().empty());
    EXPECT_EQ(fixture.Lines().back(), "drawings: cannot list /drawings (failed)");
  }
}

TEST(DrawingViewer, SleepAndDestructionCloseAnUnfinishedListing) {
  for (const bool sleep : {false, true}) {
    Fixture fixture;
    fixture.Put("a.svg", Svg(40, 24, ""));
    fixture.clock.step = DrawingViewer::kSliceUs;
    fixture.Start();
    fixture.viewer->Tick();  // Read the first name but leave the directory open.
    ASSERT_EQ(fixture.storage.directoryCloses, 0);
    if (sleep) {
      fixture.viewer->Sleep();
      fixture.Settle();
      EXPECT_EQ(fixture.viewer->CurrentState(), State::kAsleep);
      EXPECT_EQ(fixture.viewer->Drawings(), 0U);
      EXPECT_EQ(fixture.storage.directoryCloses, 1);
    }
    fixture.viewer.reset();
    EXPECT_EQ(fixture.storage.directoryCloses, 1);
    EXPECT_TRUE(fixture.Refreshes().empty());
  }
}

TEST(DrawingViewer, SortsOnlyTheFirstMatchingFilesUpToTheLimit) {
  Fixture fixture;
  for (std::size_t i = 0; i <= DrawingViewer::kMostDrawings; ++i) {
    fixture.Put(std::to_string(1000 + i) + ".svg", Svg(40, 24, ""));
  }
  fixture.storage.listBackwards = true;
  fixture.storage.failListingAfter = static_cast<int>(DrawingViewer::kMostDrawings);
  fixture.Start();
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->Drawings(), DrawingViewer::kMostDrawings);
  EXPECT_EQ(fixture.storage.directoryCloses, 1);
  ASSERT_FALSE(fixture.Lines().empty());
  EXPECT_NE(fixture.Lines().back().find("1001.svg, ok"), std::string::npos);
}

TEST(DrawingViewer, WritesEachBandToBothPlanes) {
  Fixture fixture;
  fixture.Put("a.svg", Svg(40, 24, "<rect width='20' height='24'/>"));
  fixture.Start();
  fixture.Settle();
  // Two bands, of 16 rows and 8, each written to the new-image plane and to the
  // old one for the refresh.
  std::vector<std::pair<bn::hw::DisplayPlane, std::uint16_t>> writes;
  for (const FakeDisplay::Call& call : Writes(fixture.display)) {
    writes.emplace_back(call.plane, call.firstRow);
  }
  const std::vector<std::pair<bn::hw::DisplayPlane, std::uint16_t>> expected = {{bn::hw::DisplayPlane::kNew, 0},
                                                                                {bn::hw::DisplayPlane::kOld, 0},
                                                                                {bn::hw::DisplayPlane::kNew, 16},
                                                                                {bn::hw::DisplayPlane::kOld, 16}};
  EXPECT_EQ(writes, expected);
  EXPECT_EQ(fixture.display.memory[0], fixture.display.memory[1]);
  for (std::size_t y = 0; y < 24; ++y) {
    EXPECT_TRUE(fixture.Black(0, y) && fixture.Black(19, y) && !fixture.Black(20, y) && !fixture.Black(39, y)) << y;
  }
}

TEST(DrawingViewer, FitsADrawingToThePageAsLargeAsItFitsAndCentersIt) {
  Fixture fixture;
  fixture.Put("a.svg", Svg(10, 10, "<rect width='10' height='10'/>"));
  fixture.Start();
  fixture.Settle();
  // 24 by 24, with 8 on either side.
  for (std::size_t x = 0; x < 40; ++x) {
    EXPECT_EQ(fixture.Black(x, 12), x >= 8 && x < 32) << x;
  }
  EXPECT_EQ(fixture.BlackCount(), 24U * 24U);
}

TEST(DrawingViewer, DrawsAHairlineAPixelWideAndSolid) {
  // A line a tenth of a pixel wide, which, drawn at that width and dithered,
  // would be a few dots.
  Fixture fixture;
  fixture.Put("a.svg", Svg(40, 24, "<line x1='2' y1='12.5' x2='38' y2='12.5' stroke='#000' stroke-width='.1'/>"));
  fixture.Start();
  fixture.Settle();
  for (std::size_t x = 0; x < 40; ++x) {
    EXPECT_EQ(fixture.Black(x, 12), x >= 2 && x < 38) << x;
  }
  EXPECT_EQ(fixture.BlackCount(), 36U);
}

TEST(DrawingViewer, RotatesADrawingAsThePanelIsRotatedForReading) {
  // The panel's picture is turned a quarter clockwise to be read: a page
  // 24 wide and 40 high, whose top is the panel's left.
  Fixture fixture;
  fixture.display.turn = bn::core::PanelTurn::kClockwise;
  fixture.Put("a.svg", Svg(24, 40, "<rect width='24' height='10'/><rect width='6' height='40'/>"));
  fixture.Start();
  fixture.Settle();
  for (std::size_t y = 0; y < 24; ++y) {
    for (std::size_t x = 0; x < 40; ++x) {
      // The page's top ten rows are the panel's first ten columns, and its
      // left six columns the panel's bottom six rows.
      EXPECT_EQ(fixture.Black(x, y), x < 10 || y >= 18) << x << "," << y;
    }
  }
}

TEST(DrawingViewer, DithersAGrayToDotsAsDarkOnAverage) {
  Fixture fixture;
  fixture.Put("a.svg", Svg(40, 24, "<rect width='40' height='24' fill='#808080'/>"));
  fixture.Start();
  fixture.Settle();
  const std::size_t black = fixture.BlackCount();
  EXPECT_NEAR(static_cast<double>(black), (40.0 * 24.0) / 2, 20.0);
}

TEST(DrawingViewer, OnATourShowsEachDrawingTwiceWithNoPressTheSecondTimeFromTheCacheThenStops) {
  Fixture fixture;
  for (const char* name : {"1.svg", "2.svg", "3.svg"}) {
    fixture.Put(name, Svg(40, 24, "<circle cx='20' cy='12' r='9'/>"));
  }
  fixture.Start(true);
  for (int settled = 0; settled < 12; ++settled) {
    fixture.Settle();
  }
  EXPECT_EQ(fixture.viewer->Shown(), 6U);
  EXPECT_EQ(fixture.viewer->Current(), 2U);
  const std::vector<std::string> lines = fixture.Lines();
  ASSERT_EQ(lines.size(), 7U);
  for (std::size_t i = 0; i < 3; ++i) {
    EXPECT_EQ(lines[i].find("drawing " + std::to_string(i + 1) + " of 3: "), 0U) << lines[i];
    EXPECT_EQ(lines[i].find(", from the cache"), std::string::npos) << lines[i];
    EXPECT_EQ(lines[i + 3].find("drawing " + std::to_string(i + 1) + " of 3: " + std::to_string(i + 1) +
                                ".svg, from the cache, "),
              0U)
        << lines[i + 3];
  }
  EXPECT_EQ(lines[6], "drawings: the tour is over, 6 shown");
  // The viewer logs the time of each one, and the cache reports what it did.
  EXPECT_EQ(fixture.Lines(true).size(), 9U);
  const std::vector<std::string> cached = fixture.CacheLines();
  ASSERT_EQ(cached.size(), 6U);
  for (std::size_t i = 0; i < 3; ++i) {
    EXPECT_EQ(cached[i].find("drawing " + std::to_string(i + 1) + " cache: stored, "), 0U) << cached[i];
    EXPECT_EQ(cached[i + 3].find("drawing " + std::to_string(i + 1) + " cache: read "), 0U) << cached[i + 3];
  }
}

TEST(DrawingViewer, OnATourShowsASingleDrawingTwice) {
  Fixture fixture;
  fixture.Put("1.svg", Svg(40, 24, "<circle cx='20' cy='12' r='9'/>"));
  fixture.Start(true);
  for (int settled = 0; settled < 4; ++settled) {
    fixture.Settle();
  }
  EXPECT_EQ(fixture.viewer->Shown(), 2U);
  const std::vector<std::string> lines = fixture.Lines();
  ASSERT_EQ(lines.size(), 3U);
  EXPECT_EQ(lines[1].find("drawing 1 of 1: 1.svg, from the cache, "), 0U) << lines[1];
  EXPECT_EQ(lines[2], "drawings: the tour is over, 2 shown");
}

TEST(DrawingViewer, OnATourSkipsFilesItCannotShowAndContinues) {
  // The viewer cannot show the first, one in the middle or the last: the line
  // for each states why, and the tour continues to the end.
  Fixture fixture;
  const std::string text = "Not a picture.";
  for (const char* name : {"a.png", "c.png", "e.png"}) {
    fixture.storage.Put(std::string("/drawings/") + name, {text.begin(), text.end()});
  }
  fixture.Put("b.svg", Svg(40, 24, ""));
  fixture.Put("d.svg", Svg(40, 24, ""));
  fixture.Start(true);
  for (int settled = 0; settled < 16; ++settled) {
    fixture.Settle();
  }
  EXPECT_EQ(fixture.viewer->Shown(), 4U);
  EXPECT_EQ(fixture.viewer->Current(), 4U);
  const std::vector<std::string> lines = fixture.Lines();
  ASSERT_EQ(lines.size(), 11U);
  for (const std::size_t lap : {std::size_t{0}, std::size_t{5}}) {
    EXPECT_EQ(lines[lap + 0], "picture 1 of 5: a.png, not shown: not png");
    EXPECT_EQ(lines[lap + 1].find("drawing 2 of 5: b.svg, "), 0U) << lines[lap + 1];
    EXPECT_EQ(lines[lap + 2], "picture 3 of 5: c.png, not shown: not png");
    EXPECT_EQ(lines[lap + 3].find("drawing 4 of 5: d.svg, "), 0U) << lines[lap + 3];
    EXPECT_EQ(lines[lap + 4], "picture 5 of 5: e.png, not shown: not png");
  }
  EXPECT_EQ(lines[10], "drawings: the tour is over, 4 shown");
}

TEST(DrawingViewer, AnEdgeTapTurnsOnceAndASwipeOffersBothRefreshesWithoutChangingTheDrawing) {
  Fixture fixture;
  fixture.display.Resize({.width = 200, .height = 300});
  fixture.Put("1.svg", Svg(40, 24, ""));
  fixture.Put("2.svg", Svg(40, 24, "<rect width='16' height='24'/>"));
  fixture.Start();
  fixture.Settle();
  const auto touch = [&](std::uint16_t down, InputEventKind kind = InputEventKind::kTouch) {
    fixture.viewer->OnInput({.timeUs = fixture.clock.now, .kind = kind, .across = 500, .down = down});
  };
  touch(10);
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->Current(), 0U);
  touch(20, InputEventKind::kTouchLift);
  fixture.Settle();
  ASSERT_EQ(fixture.viewer->Current(), 1U);
  const auto drawing = fixture.display.shown;
  const auto refresh = [&](std::uint16_t down) {
    touch(30);
    touch(300, InputEventKind::kTouchLift);
    touch(160);  // Too early to select a row.
    fixture.Settle();
    EXPECT_NE(fixture.display.shown, drawing);
    touch(down);
    fixture.Settle();
    EXPECT_EQ(fixture.display.shown, drawing);
    EXPECT_EQ(fixture.viewer->Current(), 1U);
  };
  refresh(160);
  EXPECT_EQ(fixture.Refreshes().back(), bn::core::RefreshMode::kHalf);
  refresh(280);
  EXPECT_EQ(fixture.Refreshes().back(), bn::core::RefreshMode::kFull);
}

TEST(DrawingViewer, StepsWithEachDirectionButtonWrappingAroundAndRedrawsWithConfirmAndBack) {
  Fixture fixture;
  for (const char* name : {"1.svg", "2.svg", "3.svg"}) {
    fixture.Put(name, Svg(40, 24, ""));
  }
  fixture.Start();
  fixture.Settle();
  // Up and Left each go to the previous drawing, wrapping from the first to the
  // last; Down and Right each go to the next, wrapping from the last to the
  // first.
  fixture.Press(bn::core::Button::kUp);
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->Current(), 2U);
  fixture.Press(bn::core::Button::kDown);
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->Current(), 0U);
  fixture.Press(bn::core::Button::kLeft);
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->Current(), 2U);
  fixture.Press(bn::core::Button::kRight);
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->Current(), 0U);
  fixture.Press(bn::core::Button::kBack);
  fixture.Settle();
  fixture.Press(bn::core::Button::kConfirm);
  fixture.Settle();
  using bn::core::RefreshMode;
  EXPECT_EQ(fixture.Refreshes(),
            (std::vector<RefreshMode>{RefreshMode::kFull, RefreshMode::kHalf, RefreshMode::kHalf, RefreshMode::kHalf,
                                      RefreshMode::kHalf, RefreshMode::kFull, RefreshMode::kHalf}));
  EXPECT_EQ(fixture.viewer->Shown(), 7U);
}

TEST(DrawingViewer, AbandonsADrawingInProgressForTheOneAPressRequests) {
  Fixture fixture;
  std::string many;
  for (int shape = 0; shape < 400; ++shape) {
    many += "<rect x='" + std::to_string(shape % 30) + "' width='3' height='3'/>";
  }
  fixture.Put("1.svg", Svg(40, 24, many));
  fixture.Put("2.svg", Svg(40, 24, "<rect width='40' height='24'/>"));
  fixture.clock.step = 1000;  // So that a turn draws little.
  fixture.Start();
  fixture.viewer->Tick();
  fixture.viewer->Tick();
  EXPECT_TRUE(fixture.Refreshes().empty());
  fixture.Press(bn::core::Button::kDown);
  fixture.clock.step = 10;
  fixture.Settle();
  EXPECT_EQ(fixture.Refreshes().size(), 1U);
  EXPECT_EQ(fixture.viewer->Current(), 1U);
  EXPECT_EQ(fixture.BlackCount(), 40U * 24U);
  EXPECT_EQ(fixture.storage.OpenCount(), 0);
}

TEST(DrawingViewer, DrawsForAboutASliceEachTurnAndNoLonger) {
  Fixture fixture;
  std::string many;
  for (int shape = 0; shape < 2000; ++shape) {
    many += "<path d='M" + std::to_string(shape % 40) + " 0l3 20-3 4z'/>";
  }
  fixture.Put("a.svg", Svg(40, 24, many));
  // Each read of the clock advances it a fifth of a millisecond: enough that a
  // turn ends because its slice is used up, not because the drawing ends.
  fixture.clock.step = 200;
  fixture.Start();
  std::uint64_t longest = 0;
  int turns = 0;
  while (fixture.viewer->Shown() == 0 && turns < 100000) {
    fixture.display.busy = false;
    const std::uint64_t before = fixture.clock.now;
    fixture.viewer->Tick();
    longest = std::max(longest, fixture.clock.now - before);
    ++turns;
  }
  EXPECT_EQ(fixture.viewer->Shown(), 1U);
  EXPECT_GT(turns, 5) << "a drawing this long takes several turns";
  // The viewer reads the clock after each call of the renderer, and a few times
  // more around them.
  EXPECT_LE(longest, DrawingViewer::kSliceUs + 2000);
}

// The turns that the viewer takes to show `file` where each reading of the clock
// finds a whole slice gone, so that a turn does no more than the least it can.
int TurnsAtLeastWorkEach(const std::string& file) {
  Fixture fixture;
  fixture.Put("a.svg", file);
  fixture.clock.step = DrawingViewer::kSliceUs;
  fixture.Start();
  int turns = 0;
  while (fixture.viewer->Shown() == 0 && turns < 100000) {
    fixture.display.busy = false;
    fixture.viewer->Tick();
    ++turns;
  }
  EXPECT_EQ(fixture.viewer->Shown(), 1U);
  return turns;
}

TEST(DrawingViewer, ReadsTheClockAfterEachCallOfTheRenderer) {
  // One path of 1,600 commands. A call of the renderer draws at most 19 of
  // them, so a turn that makes one call draws no more than that.
  std::string data = "M0 0";
  for (int i = 0; i < 1600; ++i) {
    data += "h1";
  }
  constexpr int kCommands = 1600;
  constexpr int kMostInACall = bn::draw::SvgRenderer::kMostCommandsPerStep;
  EXPECT_GE(TurnsAtLeastWorkEach(Svg(40, 24, "<path d='" + data + "'/>")), kCommands / kMostInACall);
}

TEST(DrawingViewer, ReadsTheClockAfterEachFillingItReplays) {
  // Shapes in the first of the panel's two bands. A call of the renderer fills
  // one, and so does a step of the replay that draws the band.
  constexpr int kShapes = 200;
  std::string body;
  for (int i = 0; i < kShapes; ++i) {
    body += "<rect x='" + std::to_string(i % 30) + "' width='9' height='9'/>";
  }
  EXPECT_GE(TurnsAtLeastWorkEach(Svg(40, 24, body)), 2 * kShapes);
}

TEST(DrawingViewer, DrawsAFewLinesOfAHugeOutlineOnceATurnsSliceIsOver) {
  // One arc of a circle thousands of times as large as the page, whose stroke
  // is tens of thousands of lines, and hundreds of thousands with fine round
  // dashes. It runs above the page, so the recording holds none of it, and
  // replaying it takes few turns. A renderer that did not pause would draw it
  // in one turn.
  const std::string arc = "<path fill='none' stroke='#000' d='M0 -50a99999 99999 0 1 1 1 0'";
  EXPECT_GE(TurnsAtLeastWorkEach(Svg(40, 24, arc + "/>")), 1000);
  EXPECT_GE(TurnsAtLeastWorkEach(Svg(40, 24, arc + " stroke-dasharray='1 1' stroke-linecap='round'/>")), 5000);
}

TEST(DrawingViewer, StopsADrawingAtTheMostLinesItDrawsAndLogsThat) {
  // A square, then far more arcs than the viewer draws, each of tens of
  // thousands of lines beyond the page's edges, and then a square that covers
  // the rest of the page.
  std::string data = "M0 12";
  for (int i = 0; i < 600; ++i) {
    data += "a99999 99999 0 1 1 1 0";
  }
  Fixture fixture;
  fixture.Put("a.svg", Svg(40, 24,
                           "<rect width='10' height='24'/><path fill='none' stroke='#000' stroke-width='.1' d='" +
                               data + "'/><rect width='40' height='24'/>"));
  // Settle() stops after 50 turns that request nothing of the panel, so each
  // turn must draw a good part of the lines.
  fixture.clock.step = 1;
  fixture.Start();
  fixture.Settle();
  ASSERT_EQ(fixture.viewer->Shown(), 1U);
  // The viewer shows what it drew before the outline in which it stopped.
  EXPECT_EQ(fixture.BlackCount(), 10U * 24U);
  ASSERT_EQ(fixture.Lines().size(), 1U);
  EXPECT_NE(fixture.Lines()[0].find(", the viewer stopped at 4000000 lines"), std::string::npos) << fixture.Lines()[0];
  // A second showing would stop at the same place, so the cache stores it.
  ASSERT_EQ(fixture.CacheLines().size(), 1U);
  EXPECT_EQ(fixture.CacheLines()[0].find("drawing 1 cache: stored, "), 0U) << fixture.CacheLines()[0];
}

TEST(DrawingViewer, LogsHowEachDrawingEndedAndWhatTheRendererLeftOut) {
  Fixture fixture;
  fixture.Put("words.svg",
              Svg(40, 24, "<rect width='4' height='4' stroke='#000'/><line x2='9' stroke='#000'/><text>Words</text>"));
  fixture.Start();
  fixture.Settle();
  ASSERT_FALSE(fixture.Lines().empty());
  const std::string line = fixture.Lines().back();
  EXPECT_NE(line.find("drawing 1 of 1: words.svg, ok, 1 shape, 2 strokes,"), std::string::npos) << line;
  EXPECT_NE(line.find("left out, or not drawn as written: text,"), std::string::npos) << line;
}

TEST(DrawingViewer, DrawsTheLastShapeOfAFileThatEndsRightAfterItsTag) {
  // The renderer has the shape's outline still to read, and then its stroke to
  // draw, when the viewer has passed it the last byte of the file.
  Fixture fixture;
  fixture.Put("cut.svg",
              "<svg width='40' height='24'><path d='M8 4h24v16h-24z' fill='#000' stroke='#000' stroke-width='8'/>");
  fixture.Start();
  fixture.Settle();
  EXPECT_EQ(fixture.BlackCount(), std::size_t{32} * 24);
  ASSERT_FALSE(fixture.Lines().empty());
  const std::string line = fixture.Lines().back();
  EXPECT_NE(line.find("cut.svg, truncated, 1 shape, 1 stroke,"), std::string::npos) << line;
}

TEST(DrawingViewer, LogsWhereEachDrawingsTimeWentOnceItIsShown) {
  Fixture fixture;
  fixture.Put("a.svg", Svg(40, 24, "<rect width='40' height='24'/>"));
  fixture.Start();
  fixture.Settle();
  const std::vector<std::string> timed = fixture.Lines(true);
  ASSERT_EQ(timed.size(), 2U);
  // 24 rows in bands of 16 is two bands.
  EXPECT_EQ(timed[0].find("drawing 1 timed: 2 bands, 0 KB read in "), 0U) << timed[0];
  for (const std::string_view part : {" ms; rendering ", " ms, dithering ", " ms, writing ", " ms, waiting ",
                                      " ms, other ", " ms, between turns ", " ms, refreshing "}) {
    EXPECT_NE(timed[0].find(part), std::string::npos) << part << " in " << timed[0];
  }
  // What the viewer recorded for the two bands, a chunk of 512 bytes each,
  // which it wrote and read back.
  EXPECT_EQ(timed[1].find("drawing 1 timed: spool 1 KB written in "), 0U) << timed[1];
  EXPECT_NE(timed[1].find(" ms (2 writes), 1 KB read in "), std::string::npos) << timed[1];
  EXPECT_NE(timed[1].find(" ms; replaying "), std::string::npos) << timed[1];
  // The viewer does not time a drawing that it abandons for another.
  EXPECT_EQ(fixture.Lines().size(), 1U);
}

// The reads that the viewer made of drawings' files. The spool's reads are 512
// bytes each.
std::size_t DrawingReads(const Fixture& fixture) {
  std::size_t count = 0;
  for (const auto& call : fixture.storage.reads) {
    count += call.size == DrawingViewer::kReadBytes ? 1 : 0;
  }
  return count;
}

TEST(DrawingViewer, ReadsADrawingOnceForItsSizeAndOnceToRecordWhatItDraws) {
  // A file of several kilobytes, which the viewer reads a kilobyte at a time:
  // once up to its first tag, and once whole, however many bands the panel has.
  Fixture fixture;
  std::string body;
  for (int i = 0; i < 200; ++i) {
    body += "<circle cx='" + std::to_string(i % 40) + "' cy='" + std::to_string(i % 24) + "' r='3'/>";
  }
  const std::string file = Svg(40, 24, body);
  fixture.Put("a.svg", file);
  fixture.Start();
  fixture.Settle();
  ASSERT_EQ(fixture.viewer->Shown(), 1U);
  EXPECT_EQ(DrawingReads(fixture), 1 + ((file.size() + DrawingViewer::kReadBytes - 1) / DrawingViewer::kReadBytes));
}

TEST(DrawingViewer, WritesTheRecordingToTheCardAFewKilobytesAtATime) {
  // A panel wide enough for a band of grays of several kilobytes, and a drawing
  // that records many chunks. The viewer gathers the chunks and writes them to
  // the card as many to a write as the band of grays holds (400 by 16 bytes, so
  // 12 chunks), and the panel shows the same as when the viewer records
  // nothing.
  std::string body;
  for (int i = 0; i < 300; ++i) {
    body += "<circle cx='" + std::to_string((i * 37) % 400) + "' cy='" + std::to_string((i * 23) % 240) + "' r='" +
            std::to_string(3 + (i % 9)) + "' fill='#" + std::to_string(100 + (i % 800)) + "'/>";
  }
  const std::string file = Svg(400, 240, body);
  Fixture kept;
  kept.display.Resize({.width = 400, .height = 240});
  kept.Put("a.svg", file);
  kept.Start();
  kept.Settle();
  Fixture direct;
  direct.display.Resize({.width = 400, .height = 240});
  direct.Put("a.svg", file);
  direct.storage.failWrites = bn::core::StorageStatus::kFailed;
  direct.Start();
  direct.Settle();
  ASSERT_EQ(kept.viewer->Shown(), 1U);
  ASSERT_EQ(direct.viewer->Shown(), 1U);
  for (std::size_t y = 0; y < 240; ++y) {
    for (std::size_t x = 0; x < 400; ++x) {
      ASSERT_EQ(kept.Black(x, y), direct.Black(x, y)) << x << "," << y;
    }
  }
  const std::size_t chunks =
      kept.storage.entries.at(std::string(DrawingViewer::kSpoolPath)).data.size() / bn::draw::SpoolWriter::kChunkBytes;
  ASSERT_GT(chunks, 32U);
  // The spool's line reports how many writes it took.
  const std::vector<std::string> timed = kept.Lines(true);
  ASSERT_EQ(timed.size(), 2U);
  const std::size_t at = timed[1].find(" ms (");
  ASSERT_NE(at, std::string::npos) << timed[1];
  const std::size_t writes = std::strtoul(timed[1].c_str() + at + 5, nullptr, 10);
  EXPECT_GT(writes, 0U);
  EXPECT_LE(writes, (chunks / 12) + 1) << timed[1];
}

TEST(DrawingViewer, DrawsTheSameWhenTheCardCannotStoreTheRecording) {
  const std::string file = Svg(40, 24, "<circle cx='20' cy='12' r='9'/><rect x='2' y='2' width='9' height='20'/>");
  Fixture kept;
  kept.Put("a.svg", file);
  kept.Start();
  kept.Settle();
  Fixture refused;
  refused.Put("a.svg", file);
  refused.storage.failWrites = bn::core::StorageStatus::kFailed;
  refused.Start();
  refused.Settle();
  ASSERT_EQ(refused.viewer->Shown(), 1U);
  EXPECT_EQ(refused.BlackCount(), kept.BlackCount());
  EXPECT_GT(refused.BlackCount(), 100U);
  const std::vector<std::string> timed = refused.Lines(true);
  ASSERT_EQ(timed.size(), 2U);
  EXPECT_EQ(timed[1], "drawing 1 timed: not spooled: store failed");
}

TEST(DrawingViewer, DoesNotStoreADrawingWhoseFileItCouldNotReadWhileDrawingOneBand) {
  // A panel of four bands. A folder stands where the viewer would record the
  // drawing, so the viewer reads the file again for each band.
  const std::string file = Svg(40, 64, "<rect x='4' width='20' height='64'/>");
  const auto put = [&file](Fixture& fixture) {
    fixture.display.Resize({.width = 40, .height = 64});
    fixture.Put("a.svg", file);
    fixture.storage.Put(std::string(DrawingViewer::kSpoolPath) + "/file", {});
  };
  Fixture whole;
  put(whole);
  whole.Start();
  whole.Settle();
  ASSERT_EQ(whole.BlackCount(), 20U * 64U);

  // The first read finds the drawing's size, and each band takes one. The read
  // for the second band fails.
  Fixture fixture;
  put(fixture);
  fixture.storage.failReadAfter = 2;
  fixture.Start();
  fixture.Settle();
  ASSERT_EQ(fixture.viewer->Shown(), 1U);
  EXPECT_EQ(fixture.storage.readsFailed, 1);
  EXPECT_LT(fixture.BlackCount(), 20U * 64U);
  ASSERT_EQ(fixture.Lines().size(), 1U);
  EXPECT_NE(fixture.Lines()[0].find(", the viewer could not read the whole file"), std::string::npos)
      << fixture.Lines()[0];
  ASSERT_EQ(fixture.CacheLines().size(), 1U);
  EXPECT_EQ(fixture.CacheLines()[0], "drawing 1 cache: not stored: the viewer could not read the whole file");

  // So the next time, the viewer draws it again, and the panel shows all of it.
  fixture.Press(bn::core::Button::kConfirm);
  fixture.Settle();
  ASSERT_EQ(fixture.viewer->Shown(), 2U);
  EXPECT_EQ(fixture.display.shown, whole.display.shown);
  EXPECT_EQ(fixture.Lines()[1].find("could not read"), std::string::npos) << fixture.Lines()[1];
  EXPECT_EQ(fixture.CacheLines()[1].find("drawing 1 cache: stored, "), 0U) << fixture.CacheLines()[1];
}

TEST(DrawingViewer, ReadsNoFurtherThanAnErrorInTheFile) {
  // Each file has an error in its first bytes, or is not a drawing, and is long
  // enough to take many reads. The viewer reads its first bytes twice: once for
  // the size, and once to record what comes before the error.
  const std::string rest(20 * DrawingViewer::kReadBytes, ' ');
  for (const auto& [file, status] :
       {std::pair{Svg(40, 24, "<rect width='40' height='24'/><<" + rest), "malformed"},
        std::pair{"<svg width='40' height='24' <<" + rest, "malformed"}, std::pair{"<html>" + rest, "not svg"}}) {
    Fixture fixture;
    fixture.Put("a.svg", file);
    fixture.Start();
    fixture.Settle();
    ASSERT_EQ(fixture.viewer->Shown(), 1U);
    ASSERT_EQ(fixture.Lines().size(), 1U);
    EXPECT_NE(fixture.Lines()[0].find(std::string("a.svg, ") + status), std::string::npos) << fixture.Lines()[0];
    EXPECT_EQ(DrawingReads(fixture), 2U) << status;
  }
}

TEST(DrawingViewer, ReadsAFileWithNoTagsInItOnce) {
  Fixture fixture;
  fixture.Put("a.svg", std::string(20 * DrawingViewer::kReadBytes, 'x'));
  fixture.Start();
  fixture.Settle();
  ASSERT_EQ(fixture.viewer->Shown(), 1U);
  EXPECT_EQ(fixture.BlackCount(), 0U);
  ASSERT_EQ(fixture.Lines().size(), 1U);
  EXPECT_NE(fixture.Lines()[0].find("a.svg, not svg"), std::string::npos) << fixture.Lines()[0];
  EXPECT_EQ(DrawingReads(fixture), 20U);
}

TEST(DrawingViewer, FitsADrawingMillionsOfTimesLongerOneWayToTheWidthOfThePage) {
  // Fitted to the page, each drawing is less than a 4,096th of a pixel across
  // its short side, which leaves nothing to see. What it holds must not appear
  // at a scale and a place of its own.
  const std::string body = "><rect x='4' y='4' width='30' height='16'/></svg>";
  for (const std::string& size : {std::string("width='300000' height='.1'"), std::string("width='.1' height='300000'"),
                                  std::string("viewBox='0 0 300000 .1'")}) {
    for (const bn::core::PanelTurn turn : {bn::core::PanelTurn::kNone, bn::core::PanelTurn::kClockwise}) {
      Fixture fixture;
      fixture.display.turn = turn;
      fixture.Put("a.svg", std::string("<svg xmlns='http://www.w3.org/2000/svg' ").append(size).append(body));
      fixture.Start();
      fixture.Settle();
      ASSERT_EQ(fixture.viewer->Shown(), 1U);
      EXPECT_EQ(fixture.BlackCount(), 0U) << size;
      ASSERT_EQ(fixture.CacheLines().size(), 1U);
      EXPECT_EQ(fixture.CacheLines()[0].find("drawing 1 cache: stored, "), 0U) << fixture.CacheLines()[0];
    }
  }
}

TEST(DrawingViewer, CreatesTheFolderForItsRecordingWhereTheCacheHasNotCreatedIt) {
  // On a card without the hidden folder, the picture cache usually creates the
  // folder before the viewer records a drawing in it. Where the viewer cannot
  // store the drawing in the cache, because the card does not say how long its
  // file is, the viewer creates the folder itself, and still records the
  // drawing.
  Fixture fixture;
  fixture.storage.failStatOf = "/drawings/a.svg";
  fixture.Put("a.svg", Svg(40, 24, "<rect width='40' height='24'/>"));
  fixture.Start();
  fixture.Settle();
  ASSERT_EQ(fixture.viewer->Shown(), 1U);
  EXPECT_FALSE(fixture.storage.Has(std::string(DrawingViewer::kCachePath)));
  EXPECT_TRUE(fixture.storage.Has(std::string(DrawingViewer::kSpoolPath)));
  const std::vector<std::string> timed = fixture.Lines(true);
  ASSERT_EQ(timed.size(), 2U);
  EXPECT_EQ(timed[1].find("drawing 1 timed: spool 1 KB written in "), 0U) << timed[1];
}

TEST(DrawingViewer, LeavesThePanelBlankWithNoDrawingsAndLogsWhy) {
  Fixture fixture;
  fixture.Start();
  fixture.Settle(100);
  EXPECT_EQ(fixture.viewer->Drawings(), 0U);
  EXPECT_TRUE(fixture.Refreshes().empty());
  ASSERT_FALSE(fixture.Lines().empty());
  EXPECT_EQ(fixture.Lines().back(), "drawings: /drawings holds no drawing or picture");
  // The viewer draws a file that is not a drawing, or a broken drawing, as far
  // as it goes, and the file's line states what the file is.
  Fixture broken;
  broken.Put("a.svg", "<html/>");
  broken.Put("b.svg", Svg(40, 24, "<rect width='40' height='24'/><<"));
  broken.Start();
  broken.Settle();
  broken.Press(bn::core::Button::kDown);
  broken.Settle();
  const std::vector<std::string> lines = broken.Lines();
  ASSERT_GE(lines.size(), 2U);
  EXPECT_NE(lines[lines.size() - 2].find("a.svg, not svg"), std::string::npos) << lines[lines.size() - 2];
  EXPECT_NE(lines.back().find("b.svg, malformed"), std::string::npos) << lines.back();
  EXPECT_EQ(broken.BlackCount(), 40U * 24U);
}

TEST(DrawingViewer, SleepsOnRequestOnceThePanelIsAtRest) {
  Fixture fixture;
  fixture.Put("a.svg", Svg(40, 24, "<rect width='4' height='4'/>"));
  fixture.Start();
  fixture.Settle();
  fixture.viewer->Sleep();
  EXPECT_FALSE(fixture.viewer->Resting());
  fixture.viewer->Tick();
  EXPECT_EQ(fixture.viewer->CurrentState(), State::kAsleep);
  EXPECT_TRUE(fixture.viewer->Resting());
  EXPECT_EQ(fixture.display.calls.back().op, Op::kSleep);
}

TEST(DrawingViewer, FailsWithNoPanel) {
  Fixture fixture;
  fixture.display.present = false;
  fixture.Put("a.svg", Svg(40, 24, ""));
  fixture.Start();
  EXPECT_EQ(fixture.viewer->CurrentState(), State::kFailed);
  EXPECT_TRUE(fixture.viewer->Resting());
}

// ---- Pictures ----

// A gray PNG, `width` by `height`, with each pixel the value `gray` returns for
// it.
template <typename Gray>
std::vector<std::uint8_t> GrayPng(std::uint32_t width, std::uint32_t height, Gray gray, std::uint8_t interlace = 0) {
  bn::test::PngPicture picture;
  picture.width = width;
  picture.height = height;
  picture.depth = 8;
  picture.colour = 0;
  for (std::uint32_t y = 0; y < height; ++y) {
    for (std::uint32_t x = 0; x < width; ++x) {
      picture.rows.push_back(static_cast<std::uint8_t>(gray(x, y)));
    }
  }
  const std::array<std::uint8_t, 1> none = {0};
  std::vector<std::uint8_t> file = bn::test::PngFor(picture, none);
  if (interlace != 0) {
    // Replace the header's last byte, and correct its checksum.
    bn::test::PngFile again;
    again.Header(width, height, 8, 0, interlace);
    std::copy(again.Bytes().begin() + 8, again.Bytes().end(), file.begin() + 8);
  }
  return file;
}

// A gray GIF, `width` by `height`, with each pixel the value `gray` returns for
// it, in a table of every gray; interlaced if requested.
template <typename Gray>
std::vector<std::uint8_t> GrayGif(std::uint32_t width, std::uint32_t height, Gray gray, bool interlaced = false) {
  bn::test::GifImage image;
  image.width = static_cast<std::uint16_t>(width);
  image.height = static_cast<std::uint16_t>(height);
  image.interlaced = interlaced;
  for (std::uint32_t y = 0; y < height; ++y) {
    for (std::uint32_t x = 0; x < width; ++x) {
      image.indices.push_back(static_cast<std::uint8_t>(gray(x, y)));
    }
  }
  std::vector<bn::test::GifColour> table;
  table.reserve(256);
  for (unsigned level = 0; level < 256; ++level) {
    const auto shade = static_cast<std::uint8_t>(level);
    table.push_back({shade, shade, shade});
  }
  bn::test::GifFile gif;
  gif.Screen(image.width, image.height, table).Image(image).End();
  return gif.Bytes();
}

TEST(DrawingViewer, ShowsAPictureFittedToThePageAndCentered) {
  // Black, twice as wide as high: shown at the page's width and a little more
  // than half its height, centered vertically.
  Fixture fixture;
  fixture.storage.Put("/drawings/p.png", GrayPng(20, 10, [](auto, auto) { return 0; }));
  fixture.Start();
  fixture.Settle();
  ASSERT_EQ(fixture.viewer->Shown(), 1U) << (fixture.Lines().empty() ? "" : fixture.Lines().back());
  for (std::size_t y = 0; y < 24; ++y) {
    for (std::size_t x = 0; x < 40; ++x) {
      EXPECT_EQ(fixture.Black(x, y), y >= 2 && y < 22) << x << "," << y;
    }
  }
  ASSERT_EQ(fixture.Refreshes(), std::vector<bn::core::RefreshMode>{bn::core::RefreshMode::kFull});
}

TEST(DrawingViewer, RotatesAPictureAsThePanelIsRotatedForReading) {
  // With the panel turned a quarter clockwise for reading, the page's top is
  // the panel's left: a picture that is black above and white below shows black
  // on the left.
  Fixture fixture;
  fixture.display.turn = bn::core::PanelTurn::kClockwise;
  fixture.storage.Put("/drawings/p.png", GrayPng(24, 40, [](auto, std::uint32_t y) { return y < 20 ? 0 : 255; }));
  fixture.Start();
  fixture.Settle();
  ASSERT_EQ(fixture.viewer->Shown(), 1U);
  for (std::size_t y = 0; y < 24; ++y) {
    for (std::size_t x = 0; x < 40; ++x) {
      EXPECT_EQ(fixture.Black(x, y), x < 20) << x << "," << y;
    }
  }
}

TEST(DrawingViewer, PassesThePanelNoBandBeforeDrawingIt) {
  // Two bands. The test runs turns of the panel alone while the viewer has not
  // yet drawn the second, and the panel writes nothing more than the first.
  Fixture fixture;
  fixture.Put("a.svg", Svg(40, 24, "<rect width='20' height='24'/>"));
  fixture.Start();
  for (int turn = 0; turn < 1000 && Writes(fixture.display).size() < 2; ++turn) {
    fixture.viewer->Tick();
  }
  ASSERT_EQ(Writes(fixture.display).size(), 2U) << "the first band, to both planes";
  for (int turn = 0; turn < 10; ++turn) {
    fixture.planes.Tick(fixture.clock.now + 100'000);
  }
  EXPECT_EQ(Writes(fixture.display).size(), 2U);
  EXPECT_EQ(fixture.display.Count(Op::kRefresh), 0U);
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->Shown(), 1U);
  EXPECT_EQ(Writes(fixture.display).size(), 4U);
}

TEST(DrawingViewer, WritesAPictureEightRowsAtATimeToBothPlanes) {
  // A panel of 400 rows, black down to the middle and white below: the viewer
  // reads the picture once and writes it as it comes, in strips of eight rows,
  // each to both planes, every row once.
  Fixture fixture;
  fixture.display.Resize({.width = 40, .height = 400});
  fixture.storage.Put("/drawings/p.png", GrayPng(4, 40, [](auto, std::uint32_t y) { return y < 20 ? 0 : 255; }));
  fixture.Start();
  fixture.Settle();
  ASSERT_EQ(fixture.viewer->Shown(), 1U);
  for (std::size_t y = 0; y < 400; ++y) {
    // Away from the edge, where black and white are blended and dithered.
    if (y < 180 || y >= 220) {
      for (std::size_t x = 0; x < 40; ++x) {
        ASSERT_EQ(fixture.Black(x, y), y < 200) << x << "," << y;
      }
    }
  }
  // Each strip is whole rows of the panel, written as rows.
  const std::vector<FakeDisplay::Call> writes = Writes(fixture.display);
  ASSERT_EQ(writes.size(), 100U);
  for (std::size_t at = 0; at < writes.size(); ++at) {
    EXPECT_EQ(writes[at].plane, at % 2 == 0 ? bn::hw::DisplayPlane::kNew : bn::hw::DisplayPlane::kOld);
    EXPECT_EQ(writes[at].firstRow, (at / 2) * 8);
    EXPECT_EQ(writes[at].rowCount, 8U);
  }
}

TEST(DrawingViewer, WritesAPictureToARotatedPanelOneColumnAByteWideAtATime) {
  // On a panel turned a quarter, eight of the page's rows are a column of the
  // panel one byte wide and the panel's height. The viewer writes them as they
  // come, each to both planes, every column once, and keeps none of the panel.
  for (const bn::core::PanelTurn turn : {bn::core::PanelTurn::kClockwise, bn::core::PanelTurn::kAnticlockwise}) {
    Fixture fixture;
    fixture.display.turn = turn;
    fixture.display.Resize({.width = 80, .height = 24});
    fixture.storage.Put("/drawings/p.png", GrayPng(24, 80, [](auto, std::uint32_t y) { return y < 40 ? 0 : 255; }));
    fixture.Start();
    fixture.Settle();
    ASSERT_EQ(fixture.viewer->Shown(), 1U);
    const std::vector<FakeDisplay::Call> writes = Writes(fixture.display);
    ASSERT_EQ(writes.size(), 20U);
    std::vector<int> columns(10, 0);
    for (std::size_t at = 0; at < writes.size(); ++at) {
      const bn::hw::DisplayWindow& window = writes[at].window;
      EXPECT_EQ(writes[at].plane, at % 2 == 0 ? bn::hw::DisplayPlane::kNew : bn::hw::DisplayPlane::kOld);
      EXPECT_EQ(window.firstRow, 0U);
      EXPECT_EQ(window.rows, 24U);
      EXPECT_EQ(window.bytes, 1U);
      ASSERT_LT(window.firstByte, 10U);
      ++columns[window.firstByte];
    }
    EXPECT_EQ(columns, std::vector<int>(10, 2));
    // The page's top, black, is the panel's left turned clockwise, and its
    // right turned anticlockwise.
    const bool clockwise = turn == bn::core::PanelTurn::kClockwise;
    for (std::size_t y = 0; y < 24; ++y) {
      EXPECT_EQ(fixture.Black(0, y), clockwise) << y;
      EXPECT_EQ(fixture.Black(79, y), !clockwise) << y;
    }
  }
}

TEST(DrawingViewer, ReadsNoMoreThanAPictureFileAndItsHeader) {
  // The viewer reads the picture's header, and then the whole file once, on a
  // panel for which it would once have read the picture three times. The test
  // allows 16 KB for the header.
  Fixture fixture;
  fixture.display.Resize({.width = 40, .height = 400});
  const std::vector<std::uint8_t> file = GrayPng(300, 300, [](std::uint32_t x, std::uint32_t y) {
    // Grays that do not compress.
    return static_cast<std::uint8_t>(((x * 2654435761U) ^ (y * 2246822519U)) >> 24U);
  });
  ASSERT_GT(file.size(), 32768U);
  fixture.storage.Put("/drawings/p.png", file);
  fixture.Start();
  fixture.Settle();
  ASSERT_EQ(fixture.viewer->Shown(), 1U);
  std::size_t asked = 0;
  for (const auto& read : fixture.storage.reads) {
    asked += read.size;
  }
  EXPECT_LT(asked, file.size() + 16384) << "of " << file.size();
}

TEST(DrawingViewer, DithersAGrayPictureToDotsAsDarkOnAverage) {
  Fixture fixture;
  fixture.storage.Put("/drawings/p.png", GrayPng(40, 24, [](auto, auto) { return 128; }));
  fixture.Start();
  fixture.Settle();
  const std::size_t black = fixture.BlackCount();
  EXPECT_GT(black, 40U * 24U * 2 / 5);
  EXPECT_LT(black, 40U * 24U * 3 / 5);
}

TEST(DrawingViewer, LogsHowEachPictureEndedAndHowLongItTook) {
  Fixture fixture;
  fixture.storage.Put("/drawings/p.png", GrayPng(20, 10, [](auto, auto) { return 0; }));
  fixture.Start();
  fixture.Settle();
  ASSERT_FALSE(fixture.Lines().empty());
  const std::string line = fixture.Lines().back();
  EXPECT_EQ(line.rfind("picture 1 of 1: p.png, ok, 20x10 gray shown 40x20: reading ", 0), 0U) << line;
  for (const char* part : {" ms, scaling ", " ms, dithering ", " ms, writing "}) {
    EXPECT_NE(line.find(part), std::string::npos) << part << " in " << line;
  }
  EXPECT_EQ(line.substr(line.size() - 3), " ms") << line;
}

TEST(DrawingViewer, ShowsPicturesAndDrawingsTogetherInTheOrderOfTheirNames) {
  Fixture fixture;
  fixture.storage.Put("/drawings/a.png", GrayPng(40, 24, [](auto, auto) { return 0; }));
  fixture.Put("b.svg", Svg(40, 24, ""));
  fixture.Start();
  EXPECT_EQ(fixture.viewer->Drawings(), 2U);
  fixture.Settle();
  EXPECT_EQ(fixture.BlackCount(), 40U * 24U);
  ASSERT_FALSE(fixture.Lines().empty());
  EXPECT_EQ(fixture.Lines().back().rfind("picture 1 of 2: a.png, ok", 0), 0U) << fixture.Lines().back();
  fixture.Press(bn::core::Button::kDown);
  fixture.Settle();
  EXPECT_EQ(fixture.BlackCount(), 0U);
  EXPECT_EQ(fixture.Lines().back().rfind("drawing 2 of 2: b.svg, ok", 0), 0U) << fixture.Lines().back();
  fixture.Press(bn::core::Button::kDown);
  fixture.Settle();
  EXPECT_EQ(fixture.BlackCount(), 40U * 24U);
}

TEST(DrawingViewer, LogsWhyItDoesNotShowAPictureAndLeavesThePanelUnchanged) {
  const auto notShown = [](const std::vector<std::uint8_t>& file) {
    Fixture fixture;
    fixture.storage.Put("/drawings/p.png", file);
    fixture.Start();
    fixture.Settle();
    EXPECT_EQ(fixture.viewer->Shown(), 0U);
    EXPECT_TRUE(fixture.Refreshes().empty());
    return fixture.Lines().empty() ? std::string() : fixture.Lines().back();
  };
  const std::string text = "Not a picture.";
  EXPECT_EQ(notShown({text.begin(), text.end()}), "picture 1 of 1: p.png, not shown: not png");
  EXPECT_EQ(notShown(GrayPng(4, 4, [](auto, auto) { return 0; }, 1)), "picture 1 of 1: p.png, not shown: interlaced");
  // Wider than the memory for its rows allows.
  EXPECT_EQ(notShown(GrayPng(15361, 1, [](auto, auto) { return 0; })),
            "picture 1 of 1: p.png, not shown: its rows need 16385 bytes");
  // More pixels than the picture maker accepts: the file is its header alone.
  bn::test::PngFile tooLarge;
  tooLarge.Header(4097, 4097, 8, 0, 0);
  tooLarge.End();
  EXPECT_EQ(notShown(tooLarge.Bytes()), "picture 1 of 1: p.png, not shown: too large");
}

TEST(DrawingViewer, ShowsAGifAsItShowsAPngOfTheSameGrays) {
  const auto gray = [](std::uint32_t x, std::uint32_t y) {
    return static_cast<std::uint8_t>(((x * 7) + (y * 13)) % 256);
  };
  std::vector<std::vector<std::uint8_t>> shown;
  for (const char* name : {"p.png", "p.gif"}) {
    Fixture fixture;
    const std::string_view kind(name);
    fixture.storage.Put(std::string("/drawings/") + name,
                        kind.ends_with(".gif") ? GrayGif(30, 20, gray) : GrayPng(30, 20, gray));
    fixture.Start();
    fixture.Settle();
    ASSERT_EQ(fixture.viewer->Shown(), 1U) << name;
    shown.push_back(fixture.display.shown);
    if (kind.ends_with(".gif")) {
      ASSERT_FALSE(fixture.Lines().empty());
      const std::string line = fixture.Lines().back();
      EXPECT_EQ(line.rfind("picture 1 of 1: p.gif, ok, 30x20 89a shown 36x24: reading ", 0), 0U) << line;
    }
  }
  EXPECT_EQ(shown[0], shown[1]);
}

TEST(DrawingViewer, LogsWhyItDoesNotShowAGif) {
  const auto notShown = [](const std::vector<std::uint8_t>& file) {
    Fixture fixture;
    fixture.storage.Put("/drawings/p.gif", file);
    fixture.Start();
    fixture.Settle();
    EXPECT_EQ(fixture.viewer->Shown(), 0U);
    EXPECT_TRUE(fixture.Refreshes().empty());
    return fixture.Lines().empty() ? std::string() : fixture.Lines().back();
  };
  const std::string text = "Not a picture.";
  EXPECT_EQ(notShown({text.begin(), text.end()}), "picture 1 of 1: p.gif, not shown: not gif");
  // Wider than the memory for its rows allows.
  EXPECT_EQ(notShown(GrayGif(17000, 1, [](auto, auto) { return 0; })),
            "picture 1 of 1: p.gif, not shown: its rows need 17000 bytes");
}

TEST(DrawingViewer, ShowsAWhitePageForAnInterlacedGifAndLogsWhy) {
  // Its header does not state that it is interlaced: its image's descriptor
  // does, once the viewer has begun its rows.
  Fixture fixture;
  fixture.storage.Put("/drawings/p.gif", GrayGif(20, 10, [](auto, auto) { return 0; }, true));
  fixture.Start();
  fixture.Settle();
  EXPECT_EQ(fixture.BlackCount(), 0U);
  ASSERT_FALSE(fixture.Lines().empty());
  const std::string line = fixture.Lines().back();
  EXPECT_EQ(line.rfind("picture 1 of 1: p.gif, interlaced, 20x10 89a shown 40x20: reading ", 0), 0U) << line;
}

// A gray JPEG, `width` by `height`, with each block of 8 by 8 black or white as
// `black` returns for it; progressive if requested, and CMYK if requested.
template <typename Black>
std::vector<std::uint8_t> GrayJpeg(std::uint32_t width, std::uint32_t height, Black black, bool progressive = false,
                                   bool cmyk = false) {
  bn::test::JpegPicture picture;
  picture.width = width;
  picture.height = height;
  if (cmyk) {
    picture.components = {{1, 1, 1, 0}, {2, 1, 1, 0}, {3, 1, 1, 0}, {4, 1, 1, 0}};
  }
  picture.Make(8);
  for (std::size_t i = 0; i < picture.components.size(); ++i) {
    for (std::uint32_t y = 0; y < picture.BlocksDown(i); ++y) {
      for (std::uint32_t x = 0; x < picture.BlocksAcross(i); ++x) {
        // An average of -128 or 127 steps of 8: black, or white.
        picture.Block(i, x, y)[0] = static_cast<std::int16_t>(black(x, y) ? -128 : 127);
      }
    }
  }
  bn::test::JpegOptions options;
  if (progressive) {
    options.frame = 0xC2;
    options.scans = bn::test::JpegUsualScans(picture);
  }
  return bn::test::JpegFile(picture, options);
}

TEST(DrawingViewer, ShowsAJpegDecodedAtTheSmallestSizeThatIsAtLeastTheSizeShown) {
  // 160 by 96, black on the left half and white on the right, and shown 40 by
  // 24: the viewer reads it at a quarter, which is that size.
  Fixture fixture;
  fixture.storage.Put("/drawings/p.jpg", GrayJpeg(160, 96, [](std::uint32_t x, auto) { return x < 10; }));
  fixture.Start();
  fixture.Settle();
  ASSERT_EQ(fixture.viewer->Shown(), 1U) << (fixture.Lines().empty() ? "" : fixture.Lines().back());
  for (std::size_t y = 0; y < 24; ++y) {
    for (std::size_t x = 0; x < 40; ++x) {
      EXPECT_EQ(fixture.Black(x, y), x < 20) << x << "," << y;
    }
  }
  const std::string line = fixture.Lines().back();
  EXPECT_EQ(line.rfind("picture 1 of 1: p.jpg, ok, 160x96 gray read at 1/4 shown 40x24: reading ", 0), 0U) << line;
}

TEST(DrawingViewer, ShowsAProgressiveJpegByEveryScanAtTheSizeOfAnyOtherJpeg) {
  // The same picture as a progressive file: the viewer reads its scans in
  // step through a second handle on the file, at a quarter, and shows what it
  // shows of the baseline file.
  Fixture fixture;
  fixture.storage.Put("/drawings/p.JPEG",
                      GrayJpeg(160, 96, [](std::uint32_t x, auto) { return x < 10; }, /*progressive=*/true));
  const int before = fixture.storage.OpenCount();
  fixture.Start();
  fixture.Settle();
  ASSERT_EQ(fixture.viewer->Shown(), 1U) << (fixture.Lines().empty() ? "" : fixture.Lines().back());
  for (std::size_t y = 0; y < 24; ++y) {
    for (std::size_t x = 0; x < 40; ++x) {
      EXPECT_EQ(fixture.Black(x, y), x < 20) << x << "," << y;
    }
  }
  const std::string line = fixture.Lines().back();
  EXPECT_EQ(line.rfind("picture 1 of 1: p.JPEG, ok, 160x96 progressive gray read at 1/4 shown 40x24: reading ", 0), 0U)
      << line;
  // It closes both handles once the picture is shown.
  EXPECT_EQ(fixture.storage.OpenCount(), before);
}

TEST(DrawingViewer, LogsWhyItDoesNotShowAJpeg) {
  Fixture fixture;
  fixture.storage.Put("/drawings/p.jpg", GrayJpeg(16, 16, [](auto, auto) { return true; }, false, /*cmyk=*/true));
  fixture.Start();
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->Shown(), 0U);
  ASSERT_FALSE(fixture.Lines().empty());
  EXPECT_EQ(fixture.Lines().back(), "picture 1 of 1: p.jpg, not shown: unsupported");
}

TEST(DrawingViewer, AbandonsAPictureItIsReadingForTheOneAPressRequests) {
  Fixture fixture;
  fixture.clock.step = 1000;  // So that a turn reads little.
  fixture.storage.Put("/drawings/a.png", GrayPng(400, 400, [](std::uint32_t x, std::uint32_t y) {
                        return static_cast<std::uint8_t>((x * 7) ^ (y * 13));
                      }));
  fixture.Put("b.svg", Svg(40, 24, "<rect width='40' height='24'/>"));
  fixture.Start();
  for (int turn = 0; turn < 3; ++turn) {
    fixture.viewer->Tick();
  }
  ASSERT_EQ(fixture.viewer->Shown(), 0U);
  fixture.Press(bn::core::Button::kDown);
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->Current(), 1U);
  EXPECT_EQ(fixture.viewer->Shown(), 1U);
  EXPECT_EQ(fixture.BlackCount(), 40U * 24U);
}

TEST(DrawingViewer, ReadsAPictureForAboutASliceEachTurnAndNoLonger) {
  Fixture fixture;
  fixture.clock.step = 500;
  fixture.storage.Put("/drawings/a.png", GrayPng(600, 600, [](std::uint32_t x, std::uint32_t y) {
                        return static_cast<std::uint8_t>((x * 3) + (y * 5));
                      }));
  fixture.Start();
  int turns = 0;
  std::uint64_t longest = 0;
  while (fixture.viewer->Shown() == 0 && turns < 100000) {
    fixture.display.busy = false;
    const std::uint64_t before = fixture.clock.now;
    fixture.viewer->Tick();
    longest = std::max(longest, fixture.clock.now - before);
    ++turns;
  }
  ASSERT_EQ(fixture.viewer->Shown(), 1U);
  EXPECT_GT(turns, 5) << "a picture this large takes several turns";
  // A turn runs past its slice by at most one step of the picture reader: a few
  // hundred reads of the clock here.
  EXPECT_LT(longest, DrawingViewer::kSliceUs + 400'000) << longest;
}

// ---- The cache ----

// What the panel shows.
std::vector<std::uint8_t> Shown(const Fixture& fixture) { return fixture.display.shown; }

// The bytes of the cache's file, and the pictures in it.
std::vector<std::uint8_t>& CacheFile(Fixture& fixture) {
  return fixture.storage.entries.at(std::string(DrawingViewer::kCachePath)).data;
}
std::vector<bn::test::StoredPicture> CachedPictures(Fixture& fixture) {
  return bn::test::StoredPictures(CacheFile(fixture));
}

TEST(DrawingViewer, ShowsFromTheCacheExactlyWhatItShowedBefore) {
  // A drawing of grays with shapes that reach past its edges, and a picture of
  // grays, neither of them the page's shape, with the panel held each way: the
  // second time, from the cache, the panel shows what it showed the first time.
  const std::string drawing = Svg(37, 19,
                                  "<circle cx='0' cy='0' r='15' fill='#777'/><rect x='20' y='-5' width='30' "
                                  "height='10' fill='#333'/><ellipse cx='18' cy='12' rx='9' ry='4' fill='#bbb'/>");
  const std::vector<std::uint8_t> picture =
      GrayPng(17, 9, [](std::uint32_t x, std::uint32_t y) { return ((x * 15) + (y * 20)) % 256; });
  for (const bn::core::PanelTurn turn : {bn::core::PanelTurn::kNone, bn::core::PanelTurn::kClockwise,
                                         bn::core::PanelTurn::kHalf, bn::core::PanelTurn::kAnticlockwise}) {
    for (const bool isPicture : {false, true}) {
      Fixture fixture;
      fixture.display.turn = turn;
      if (isPicture) {
        fixture.storage.Put("/drawings/p.png", picture);
      } else {
        fixture.Put("a.svg", drawing);
      }
      fixture.Start();
      fixture.Settle();
      ASSERT_EQ(fixture.viewer->Shown(), 1U);
      const std::vector<std::uint8_t> drawn = Shown(fixture);
      ASSERT_EQ(CachedPictures(fixture).size(), 1U);
      fixture.Press(bn::core::Button::kConfirm);
      fixture.Settle();
      ASSERT_EQ(fixture.viewer->Shown(), 2U);
      const std::vector<std::string> lines = fixture.Lines();
      ASSERT_EQ(lines.size(), 2U);
      EXPECT_NE(lines[1].find(", from the cache, "), std::string::npos) << lines[1];
      EXPECT_EQ(Shown(fixture), drawn) << int{std::to_underlying(turn)} << " " << isPicture;
      const std::vector<std::string> cached = fixture.CacheLines();
      ASSERT_EQ(cached.size(), 2U);
      EXPECT_NE(cached[0].find(" cache: stored, "), std::string::npos) << cached[0];
      EXPECT_NE(cached[1].find(" cache: read "), std::string::npos) << cached[1];
      EXPECT_EQ(fixture.storage.OpenCount(), 0);
    }
  }
}

TEST(DrawingViewer, RedrawsWhatHasChangedSinceItWasCached) {
  // The same size, different shapes: the viewer does not show what it kept.
  Fixture fixture;
  fixture.Put("a.svg", Svg(40, 24, "<rect x='0' width='20' height='24'/>"));
  fixture.Start();
  fixture.Settle();
  EXPECT_TRUE(fixture.Black(5, 12));
  fixture.Put("a.svg", Svg(40, 24, "<rect x='20' width='20' height='24'/>"));
  fixture.Press(bn::core::Button::kConfirm);
  fixture.Settle();
  ASSERT_EQ(fixture.viewer->Shown(), 2U);
  EXPECT_FALSE(fixture.Black(5, 12));
  EXPECT_TRUE(fixture.Black(35, 12));
  const std::vector<std::string> lines = fixture.Lines();
  EXPECT_EQ(lines[1].find(", from the cache"), std::string::npos) << lines[1];
  // And the viewer keeps the drawing as it is now.
  fixture.Press(bn::core::Button::kConfirm);
  fixture.Settle();
  EXPECT_NE(fixture.Lines()[2].find(", from the cache, "), std::string::npos) << fixture.Lines()[2];
  EXPECT_TRUE(fixture.Black(35, 12));
}

TEST(DrawingViewer, RedrawsAndCachesAgainWhatTheCacheFindsDamaged) {
  for (const bool cut : {false, true}) {
    Fixture fixture;
    fixture.Put("a.svg", Svg(40, 24, "<circle cx='20' cy='12' r='9' fill='#555'/>"));
    fixture.Start();
    fixture.Settle();
    const std::vector<std::uint8_t> drawn = Shown(fixture);
    // Change a byte of its last row, or cut the file short.
    const std::vector<bn::test::StoredPicture> pictures = CachedPictures(fixture);
    ASSERT_EQ(pictures.size(), 1U);
    if (cut) {
      CacheFile(fixture).resize(pictures[0].RowsEnd() - 3);
    } else {
      CacheFile(fixture)[pictures[0].RowsEnd() - 1] ^= 0x01U;
    }
    fixture.Press(bn::core::Button::kConfirm);
    fixture.Settle();
    ASSERT_EQ(fixture.viewer->Shown(), 2U);
    EXPECT_EQ(Shown(fixture), drawn);
    EXPECT_EQ(fixture.Lines()[1].find(", from the cache"), std::string::npos) << fixture.Lines()[1];
    const std::vector<std::string> cached = fixture.CacheLines();
    ASSERT_EQ(cached.size(), 2U);
    EXPECT_NE(cached[1].find(" cache: stored, "), std::string::npos) << cached[1];
    EXPECT_NE(cached[1].find(", after the cache reported its copy as damaged"), std::string::npos) << cached[1];
    fixture.Press(bn::core::Button::kConfirm);
    fixture.Settle();
    EXPECT_NE(fixture.Lines()[2].find(", from the cache, "), std::string::npos) << fixture.Lines()[2];
    EXPECT_EQ(Shown(fixture), drawn);
  }
}

TEST(DrawingViewer, LogsWhenTheCardCannotStoreWhatItShows) {
  Fixture fixture;
  fixture.Put("a.svg", Svg(40, 24, "<circle cx='20' cy='12' r='9'/>"));
  fixture.storage.failWrites = bn::core::StorageStatus::kNoSpace;
  fixture.Start();
  fixture.Settle();
  ASSERT_EQ(fixture.viewer->Shown(), 1U);
  EXPECT_GT(fixture.BlackCount(), 0U);
  const std::vector<std::string> cached = fixture.CacheLines();
  ASSERT_EQ(cached.size(), 1U);
  EXPECT_EQ(cached[0], "drawing 1 cache: not stored: store failed");
}

TEST(DrawingViewer, RedrawsADrawingItAbandonedBeforeCachingItInFull) {
  // Two drawings on a panel of ten bands: the viewer abandons the first for the
  // second once it has written one of the first's bands, and then goes back to
  // the first. It draws the first whole, and does not read it half-kept from
  // the cache.
  std::string body;
  for (int i = 0; i < 100; ++i) {
    body += "<circle cx='" + std::to_string((i * 7) % 40) + "' cy='" + std::to_string((i * 13) % 160) + "' r='" +
            std::to_string(2 + (i % 5)) + "' fill='#" + std::to_string(100 + (i % 800)) + "'/>";
  }
  const std::string file = Svg(40, 160, body);
  Fixture whole;
  whole.display.Resize({.width = 40, .height = 160});
  whole.Put("a.svg", file);
  whole.Start();
  whole.Settle();
  const std::vector<std::uint8_t> drawn = Shown(whole);

  Fixture fixture;
  fixture.display.Resize({.width = 40, .height = 160});
  fixture.Put("a.svg", file);
  fixture.Put("b.svg", Svg(40, 160, "<rect width='40' height='160'/>"));
  fixture.Start();
  const auto written = [&fixture] {
    return std::count_if(fixture.display.calls.begin(), fixture.display.calls.end(),
                         [](const FakeDisplay::Call& call) { return call.op == Op::kWrite; });
  };
  for (int turn = 0; turn < 100000 && written() < 2; ++turn) {
    fixture.display.busy = false;
    fixture.viewer->Tick();
  }
  ASSERT_EQ(written(), 2);
  fixture.Press(bn::core::Button::kDown);
  fixture.Settle();
  fixture.Press(bn::core::Button::kUp);
  fixture.Settle();
  ASSERT_EQ(fixture.viewer->Shown(), 2U);
  const std::vector<std::string> lines = fixture.Lines();
  ASSERT_EQ(lines.size(), 2U);
  EXPECT_EQ(lines[1].find("drawing 1 of 2: a.svg, ok"), 0U) << lines[1];
  EXPECT_EQ(Shown(fixture), drawn);
  // What the first time left unfinished is not in the cache.
  const std::vector<std::string> cached = fixture.CacheLines();
  ASSERT_FALSE(cached.empty());
  EXPECT_NE(cached.back().find(" cache: stored, "), std::string::npos) << cached.back();
  EXPECT_EQ(cached.back().find("damaged"), std::string::npos) << cached.back();
  EXPECT_EQ(CachedPictures(fixture).size(), 2U);
}

// ---- Grays ----

// Makes the fixture's panel show four levels, through a gray pass.
void WithGrays(Fixture& fixture, bn::core::DisplaySize size = {.width = 40, .height = 24}) {
  fixture.display.levels = 4;
  fixture.display.Resize(size);
}

// The refreshes and gray passes requested, in order, and what was to follow
// each: 'F' full, 'H' half, 'G' a gray pass; then 'p' if the voltages were
// to be switched off after it, 's' if they were to stay up.
std::string RefreshesAndAfters(const FakeDisplay& display) {
  std::string out;
  for (const FakeDisplay::Call& call : display.calls) {
    if (call.op == Op::kRefresh || call.op == Op::kGrayRefresh) {
      out += call.op == Op::kGrayRefresh ? 'G' : call.mode == bn::core::RefreshMode::kFull ? 'F' : 'H';
      out += call.after == bn::hw::AfterRefresh::kPowerOff ? 'p' : 's';
    }
  }
  return out;
}

// Four bands across the picture: black, dark gray, light gray, white.
std::uint8_t FourBands(std::uint32_t x, std::uint32_t /*y*/) { return static_cast<std::uint8_t>((x / 10) * 85); }

TEST(DrawingViewer, ShowsAPictureInFourLevelsThroughAGrayPassOnAPanelWithGrays) {
  // The viewer shows it first in black and white, with each gray as black, and
  // keeps the voltages up; then the gray pass, after which the four bands are
  // four levels.
  Fixture fixture;
  WithGrays(fixture);
  fixture.storage.Put("/drawings/p.png", GrayPng(40, 24, FourBands));
  fixture.Start();
  fixture.Settle();
  ASSERT_EQ(fixture.viewer->Shown(), 1U) << (fixture.Lines().empty() ? "" : fixture.Lines().back());
  EXPECT_EQ(RefreshesAndAfters(fixture.display), "FsGp");
  for (std::size_t y = 0; y < 24; ++y) {
    for (std::size_t x = 0; x < 40; ++x) {
      ASSERT_EQ(fixture.display.LevelAt(x, y), x / 10) << x << "," << y;
    }
  }
  // The planes at the gray pass: the old marks both grays, the new the
  // dark ones. Pixels 0 to 7 black; 8 and 9 black and 10 to 15 dark; 16
  // to 19 dark and 20 to 23 light; 32 to 39 white.
  ASSERT_EQ(fixture.display.oldAtGray.size(), 1U);
  const std::vector<std::uint8_t>& either = fixture.display.oldAtGray[0];
  const std::vector<std::uint8_t>& dark = fixture.display.newAtGray[0];
  EXPECT_EQ(either[0], 0x00);
  EXPECT_EQ(dark[0], 0x00);
  EXPECT_EQ(either[1], 0x3F);
  EXPECT_EQ(dark[1], 0x3F);
  EXPECT_EQ(either[2], 0xFF);
  EXPECT_EQ(dark[2], 0xF0);
  EXPECT_EQ(either[4], 0x00);
  const std::vector<std::string> timed = fixture.Lines(true);
  ASSERT_EQ(timed.size(), 1U);
  EXPECT_NE(timed[0].find(" ms; gray planes "), std::string::npos) << timed[0];
  EXPECT_NE(timed[0].find(" ms, gray pass "), std::string::npos) << timed[0];
}

TEST(DrawingViewer, PlacesEachGrayOfAPictureAtItsPixelInEachRotationOfThePanel) {
  // A square panel, so that the viewer shows a picture of its size unscaled in
  // every turn: each of the picture's four bands, black to white, is one level,
  // wherever the turn puts it.
  for (const bn::core::PanelTurn turn : {bn::core::PanelTurn::kNone, bn::core::PanelTurn::kClockwise,
                                         bn::core::PanelTurn::kHalf, bn::core::PanelTurn::kAnticlockwise}) {
    Fixture fixture;
    fixture.display.turn = turn;
    WithGrays(fixture, {.width = 40, .height = 40});
    fixture.storage.Put("/drawings/p.png", GrayPng(40, 40, FourBands));
    fixture.Start();
    fixture.Settle();
    ASSERT_EQ(fixture.viewer->Shown(), 1U);
    ASSERT_EQ(RefreshesAndAfters(fixture.display), "FsGp") << int{std::to_underlying(turn)};
    for (std::size_t y = 0; y < 40; ++y) {
      for (std::size_t x = 0; x < 40; ++x) {
        // Where the page's pixel (x, y) is on the panel.
        std::size_t panelX = x;
        std::size_t panelY = y;
        if (turn == bn::core::PanelTurn::kClockwise) {
          panelX = y;
          panelY = 39 - x;
        } else if (turn == bn::core::PanelTurn::kHalf) {
          panelX = 39 - x;
          panelY = 39 - y;
        } else if (turn == bn::core::PanelTurn::kAnticlockwise) {
          panelX = 39 - y;
          panelY = x;
        }
        ASSERT_EQ(fixture.display.LevelAt(panelX, panelY), x / 10)
            << int{std::to_underlying(turn)} << ": " << x << "," << y;
      }
    }
  }
}

TEST(DrawingViewer, ShowsAPictureInFourLevelsAgainFromTheCacheJustAsItWas) {
  // In each of the panel's turns, the second time, from the cache, the viewer
  // shows the same levels with the same two refreshes, and the cache keeps two
  // bits per pixel.
  const std::vector<std::uint8_t> picture =
      GrayPng(17, 9, [](std::uint32_t x, std::uint32_t y) { return ((x * 15) + (y * 20)) % 256; });
  for (const bn::core::PanelTurn turn : {bn::core::PanelTurn::kNone, bn::core::PanelTurn::kClockwise,
                                         bn::core::PanelTurn::kHalf, bn::core::PanelTurn::kAnticlockwise}) {
    Fixture fixture;
    fixture.display.turn = turn;
    WithGrays(fixture);
    fixture.storage.Put("/drawings/p.png", picture);
    fixture.Start();
    fixture.Settle();
    ASSERT_EQ(fixture.viewer->Shown(), 1U);
    const std::vector<std::uint8_t> levels = fixture.display.shownLevels;
    EXPECT_TRUE(std::any_of(levels.begin(), levels.end(), [](std::uint8_t level) { return level == 1; }));
    EXPECT_TRUE(std::any_of(levels.begin(), levels.end(), [](std::uint8_t level) { return level == 2; }));
    fixture.Press(bn::core::Button::kConfirm);
    fixture.Settle();
    ASSERT_EQ(fixture.viewer->Shown(), 2U);
    EXPECT_NE(fixture.Lines()[1].find(", from the cache, "), std::string::npos) << fixture.Lines()[1];
    EXPECT_EQ(fixture.display.shownLevels, levels) << int{std::to_underlying(turn)};
    EXPECT_EQ(RefreshesAndAfters(fixture.display), "FsGpHsGp") << int{std::to_underlying(turn)};
    // The cache has the picture at the size shown, and in two bits per pixel.
    const std::vector<bn::test::StoredPicture> pictures = CachedPictures(fixture);
    ASSERT_EQ(pictures.size(), 1U);
    const bool quarter = turn == bn::core::PanelTurn::kClockwise || turn == bn::core::PanelTurn::kAnticlockwise;
    const std::size_t shownWidth = quarter ? 24 : 40;
    const std::size_t shownHeight = ((18 * shownWidth) + 17) / 34;  // 9 rows for 17 across, rounded.
    EXPECT_EQ(pictures[0].width, shownWidth);
    EXPECT_EQ(pictures[0].height, shownHeight);
    EXPECT_EQ(pictures[0].rowBytes, ((shownWidth * 2) + 7) / 8);
  }
}

TEST(DrawingViewer, HasNoGrayPassForAPictureWithNoGrays) {
  Fixture fixture;
  WithGrays(fixture);
  fixture.storage.Put("/drawings/p.png", GrayPng(40, 24, [](std::uint32_t x, auto) { return x < 20 ? 0 : 255; }));
  fixture.Start();
  fixture.Settle();
  ASSERT_EQ(fixture.viewer->Shown(), 1U);
  EXPECT_EQ(RefreshesAndAfters(fixture.display), "Fp");
  const std::vector<std::string> timed = fixture.Lines(true);
  ASSERT_EQ(timed.size(), 1U);
  EXPECT_EQ(timed[0].find("gray"), std::string::npos) << timed[0];
}

TEST(DrawingViewer, LeavesAPictureInBlackAndWhiteWhenTheCacheCannotStoreIt) {
  // Its grays come back from the cache. With nothing kept, there is no gray
  // pass: the viewer switches the voltages off and logs a line that states why.
  // The panel kept the voltages up for the grays it saw, until the viewer
  // requested that they go off.
  Fixture fixture;
  WithGrays(fixture);
  fixture.storage.Put("/drawings/p.png", GrayPng(40, 24, FourBands));
  fixture.storage.failWrites = bn::core::StorageStatus::kNoSpace;
  fixture.Start();
  fixture.Settle();
  ASSERT_EQ(fixture.viewer->Shown(), 1U);
  EXPECT_EQ(RefreshesAndAfters(fixture.display), "Fs");
  EXPECT_EQ(fixture.display.Count(Op::kPowerOff), 1U);
  EXPECT_EQ(fixture.display.LevelAt(15, 12), 0);  // Dark gray, left black.
  const std::vector<std::string> timed = fixture.Lines(true);
  ASSERT_EQ(timed.size(), 1U);
  EXPECT_NE(timed[0].find("; not in grays: it was not stored in the cache"), std::string::npos) << timed[0];
}

TEST(DrawingViewer, ShowsAPictureWhoseCopyTheCardRejects) {
  // The picture is larger than what the viewer reads of it before it writes the
  // first of its rows to the cache.
  const std::vector<std::uint8_t> file = GrayPng(400, 300, [](std::uint32_t x, std::uint32_t y) {
    return static_cast<std::uint8_t>((((x * 7919U) + (y * 104'729U)) * 2'654'435'761U) >> 24U);
  });
  Fixture kept;
  kept.storage.Put("/drawings/p.png", file);
  kept.Start();
  kept.Settle();
  Fixture refused;
  refused.storage.Put("/drawings/p.png", file);
  refused.storage.failWrites = bn::core::StorageStatus::kFailed;
  refused.Start();
  refused.Settle();
  const std::vector<std::string> lines = refused.Lines(false);
  ASSERT_EQ(lines.size(), 1U);
  EXPECT_NE(lines[0].find("p.png, ok, 400x300 gray"), std::string::npos) << lines[0];
  EXPECT_GT(kept.BlackCount(), 100U);
  EXPECT_EQ(refused.BlackCount(), kept.BlackCount());
}

TEST(DrawingViewer, DoesNotKeepAPressWaitingForAPicturesGrays) {
  // Down is pressed while the black and white refresh runs: the viewer does no
  // gray pass, switches the voltages off, and goes on to the next.
  Fixture fixture;
  WithGrays(fixture);
  fixture.storage.Put("/drawings/p.png", GrayPng(40, 24, FourBands));
  fixture.storage.Put("/drawings/q.png", GrayPng(40, 24, FourBands));
  fixture.Start();
  for (int turn = 0; turn < 100000 && fixture.display.Count(Op::kRefresh) == 0; ++turn) {
    fixture.display.busy = false;
    fixture.viewer->Tick();
  }
  ASSERT_EQ(fixture.display.Count(Op::kRefresh), 1U);
  fixture.Press(bn::core::Button::kDown);
  fixture.Settle();
  ASSERT_EQ(fixture.viewer->Shown(), 2U);
  EXPECT_EQ(fixture.display.Count(Op::kPowerOff), 1U);
  EXPECT_EQ(RefreshesAndAfters(fixture.display), "FsHsGp");
  const std::vector<std::string> timed = fixture.Lines(true);
  ASSERT_EQ(timed.size(), 2U);
  EXPECT_NE(timed[0].find("; not in grays: something else was requested"), std::string::npos) << timed[0];
}

TEST(DrawingViewer, ShowsAPictureInBlackAndWhiteOnAPanelWithoutGrays) {
  Fixture fixture;
  fixture.storage.Put("/drawings/p.png", GrayPng(40, 24, FourBands));
  fixture.Start();
  fixture.Settle();
  ASSERT_EQ(fixture.viewer->Shown(), 1U);
  EXPECT_EQ(RefreshesAndAfters(fixture.display), "Fp");
  // Dark gray dithered to black and white: some of each.
  std::size_t black = 0;
  for (std::size_t y = 0; y < 24; ++y) {
    for (std::size_t x = 10; x < 20; ++x) {
      black += fixture.Black(x, y) ? 1 : 0;
    }
  }
  EXPECT_GT(black, 240U / 2);
  EXPECT_LT(black, 240U);
}

TEST(DrawingViewer, ShowsADrawingInFourLevelsThroughAGrayPassOnAPanelWithGrays) {
  // Four bands across the page, each exactly a level: the viewer shows them
  // first in black and white, keeping the voltages up, and then in four levels
  // with the gray pass.
  Fixture fixture;
  WithGrays(fixture);
  fixture.Put("a.svg", Svg(40, 24,
                           "<rect x='0' width='10' height='24' fill='#000'/><rect x='10' width='10' height='24' "
                           "fill='#555'/><rect x='20' width='10' height='24' fill='#aaa'/><rect x='30' width='10' "
                           "height='24' fill='#fff'/>"));
  fixture.Start();
  fixture.Settle();
  ASSERT_EQ(fixture.viewer->Shown(), 1U) << (fixture.Lines().empty() ? "" : fixture.Lines().back());
  EXPECT_EQ(RefreshesAndAfters(fixture.display), "FsGp");
  for (std::size_t y = 0; y < 24; ++y) {
    for (std::size_t x = 0; x < 40; ++x) {
      ASSERT_EQ(fixture.display.LevelAt(x, y), x / 10) << x << "," << y;
    }
  }
  // The planes that the gray pass received: rows of the panel, with the old
  // plane marking both grays and the new one the dark ones.
  ASSERT_EQ(fixture.display.oldAtGray.size(), 1U);
  EXPECT_EQ(fixture.display.oldAtGray[0][(12 * 5) + 1], 0x3F);
  EXPECT_EQ(fixture.display.newAtGray[0][(12 * 5) + 1], 0x3F);
  EXPECT_EQ(fixture.display.oldAtGray[0][(12 * 5) + 2], 0xFF);
  EXPECT_EQ(fixture.display.newAtGray[0][(12 * 5) + 2], 0xF0);
  const std::vector<std::string> timed = fixture.Lines(true);
  // The gray planes have a separate line, the last one, after the drawing's
  // long line and its spool's line.
  ASSERT_EQ(timed.size(), 3U);
  EXPECT_EQ(timed[2].rfind("drawing 1 timed: gray planes ", 0), 0U) << timed[2];
  EXPECT_NE(timed[2].find(" ms, gray pass "), std::string::npos) << timed[2];
}

TEST(DrawingViewer, ShowsADrawingInFourLevelsAgainFromTheCacheJustAsItWas) {
  // A drawing of grays with shapes that reach past its edges, not the page's
  // shape, in each of the panel's turns: the second time, from the cache, the
  // viewer shows the same levels with the same two refreshes, and the cache
  // keeps two bits per pixel.
  const std::string drawing = Svg(37, 19,
                                  "<circle cx='0' cy='0' r='15' fill='#777'/><rect x='20' y='-5' width='30' "
                                  "height='10' fill='#333'/><ellipse cx='18' cy='12' rx='9' ry='4' fill='#bbb'/>");
  for (const bn::core::PanelTurn turn : {bn::core::PanelTurn::kNone, bn::core::PanelTurn::kClockwise,
                                         bn::core::PanelTurn::kHalf, bn::core::PanelTurn::kAnticlockwise}) {
    Fixture fixture;
    fixture.display.turn = turn;
    WithGrays(fixture);
    fixture.Put("a.svg", drawing);
    fixture.Start();
    fixture.Settle();
    ASSERT_EQ(fixture.viewer->Shown(), 1U);
    const std::vector<std::uint8_t> levels = fixture.display.shownLevels;
    EXPECT_TRUE(std::any_of(levels.begin(), levels.end(), [](std::uint8_t level) { return level == 1; }));
    EXPECT_TRUE(std::any_of(levels.begin(), levels.end(), [](std::uint8_t level) { return level == 2; }));
    fixture.Press(bn::core::Button::kConfirm);
    fixture.Settle();
    ASSERT_EQ(fixture.viewer->Shown(), 2U);
    EXPECT_NE(fixture.Lines()[1].find(", from the cache, "), std::string::npos) << fixture.Lines()[1];
    EXPECT_EQ(fixture.display.shownLevels, levels) << int{std::to_underlying(turn)};
    EXPECT_EQ(RefreshesAndAfters(fixture.display), "FsGpHsGp") << int{std::to_underlying(turn)};
    const std::vector<bn::test::StoredPicture> pictures = CachedPictures(fixture);
    ASSERT_EQ(pictures.size(), 1U);
    EXPECT_EQ(pictures[0].levels, 4);
  }
}

TEST(DrawingViewer, HasNoGrayPassForADrawingInBlackAndWhite) {
  Fixture fixture;
  WithGrays(fixture);
  fixture.Put("a.svg", Svg(40, 24, "<rect x='0' width='20' height='24'/>"));
  fixture.Start();
  fixture.Settle();
  ASSERT_EQ(fixture.viewer->Shown(), 1U);
  EXPECT_EQ(RefreshesAndAfters(fixture.display), "Fp");
  EXPECT_EQ(fixture.display.LevelAt(5, 12), 0);
  EXPECT_EQ(fixture.display.LevelAt(25, 12), 3);
}

// ---- Drawings and pictures in the same memory ----

TEST(DrawingViewer, ShowsDrawingsAndPicturesInTurnExactlyAsItShowsEachAlone) {
  // A picture's rows, and the sums the scaler uses for it, lie in the memory
  // for what a drawing defines, and the viewer reads a picture's file through
  // the memory that it reads a drawing's file into. So the viewer shows each
  // after the other and around again, with nothing kept on the card to show
  // them from, and the panel shows what it shows of each one alone.
  const std::string defined =
      Svg(40, 24,
          "<defs><linearGradient id='g'><stop offset='0' stop-color='#000'/><stop offset='1' stop-color='#fff'/>"
          "</linearGradient><circle id='c' cx='6' cy='6' r='5'/></defs>"
          "<rect width='40' height='24' fill='url(#g)'/><use href='#c' x='4' y='3'/><use href='#c' x='24' y='10'/>");
  const std::string plain = Svg(40, 24, "<path d='M2 2L38 4L20 22Z'/><circle cx='30' cy='16' r='5' fill='#888'/>");
  const std::vector<std::uint8_t> png = GrayPng(
      80, 48, [](std::uint32_t x, std::uint32_t y) { return static_cast<std::uint8_t>(((x * 3) + (y * 5)) % 256); });
  const std::vector<std::uint8_t> jpeg =
      GrayJpeg(160, 96, [](std::uint32_t x, std::uint32_t y) { return ((x / 3) + (y / 2)) % 2 == 0; });
  const std::vector<std::uint8_t> gif = GrayGif(
      40, 24, [](std::uint32_t x, std::uint32_t y) { return static_cast<std::uint8_t>(((x * 11) + (y * 2)) % 256); });
  const auto put = [&](Fixture& fixture, const std::string& name) {
    if (name == "a.svg") {
      fixture.Put(name, defined);
    } else if (name == "c.svg") {
      fixture.Put(name, plain);
    } else if (name == "e.gif") {
      fixture.storage.Put("/drawings/" + name, gif);
    } else {
      fixture.storage.Put("/drawings/" + name, name == "b.png" ? png : jpeg);
    }
  };
  const std::vector<std::string> names = {"a.svg", "b.png", "c.svg", "d.jpg", "e.gif"};
  std::vector<std::vector<std::uint8_t>> alone;
  for (const std::string& name : names) {
    Fixture fixture;
    fixture.storage.failWrites = bn::core::StorageStatus::kNoSpace;
    put(fixture, name);
    fixture.Start();
    fixture.Settle();
    ASSERT_EQ(fixture.viewer->Shown(), 1U) << name;
    alone.push_back(fixture.display.shown);
  }
  // No two of them the same, or showing the wrong one would pass.
  for (std::size_t i = 0; i < alone.size(); ++i) {
    for (std::size_t j = i + 1; j < alone.size(); ++j) {
      ASSERT_NE(alone[i], alone[j]) << names[i] << " and " << names[j];
    }
  }

  Fixture fixture;
  fixture.storage.failWrites = bn::core::StorageStatus::kNoSpace;
  for (const std::string& name : names) {
    put(fixture, name);
  }
  fixture.Start();
  ASSERT_EQ(fixture.viewer->Drawings(), names.size());
  // Twice around, and then back the other way: a picture after a drawing, a
  // drawing after a picture, and each one after the viewer has shown it before.
  const std::vector<std::size_t> order = {0, 1, 2, 3, 4, 0, 1, 2, 3, 4, 0, 4, 3, 2, 1, 0};
  std::size_t at = 0;
  for (std::size_t step = 0; step < order.size(); ++step) {
    if (step != 0) {
      const bool down = order[step] == (at + 1) % names.size();
      fixture.Press(down ? bn::core::Button::kDown : bn::core::Button::kUp);
    }
    at = order[step];
    fixture.Settle();
    EXPECT_EQ(fixture.display.shown, alone[at]) << "step " << step << ", " << names[at];
  }
  for (const std::string& line : fixture.CacheLines()) {
    EXPECT_NE(line.find("not stored"), std::string::npos) << line;
  }
}

TEST(DrawingViewer, ShowsAPictureWhoseRowsFillTheirMemoryWithoutOverwritingTheSums) {
  // 8,000 pixels across: its two rows fill nearly all of the memory for a
  // picture's rows, and the sums the scaler uses for it lie just after them.
  Fixture fixture;
  fixture.storage.Put("/drawings/p.png", GrayPng(8000, 1600, [](std::uint32_t x, auto) {
                        return static_cast<std::uint8_t>(x < 4000 ? 0 : 255);
                      }));
  fixture.Start();
  fixture.Settle();
  ASSERT_EQ(fixture.viewer->Shown(), 1U) << (fixture.Lines().empty() ? "" : fixture.Lines().back());
  const std::string line = fixture.Lines().back();
  EXPECT_NE(line.find(", 8000x1600 gray shown 40x8: "), std::string::npos) << line;
  for (std::size_t y = 0; y < 24; ++y) {
    for (std::size_t x = 0; x < 40; ++x) {
      EXPECT_EQ(fixture.Black(x, y), x < 20 && y >= 8 && y < 16) << x << "," << y;
    }
  }
}

TEST(DrawingViewer, ShowsAPictureOnAPanelTooLongForTheScalersSumsToFitInTheMemoryForDefinitions) {
  // On a panel longer than 1,024 pixels, the scaler's sums have no room after a
  // picture's rows in the memory for what a drawing defines, so they are
  // allocated from the heap: the viewer shows the picture the same, and a
  // drawing after it.
  Fixture fixture;
  fixture.display.Resize({.width = 1100, .height = 16});
  fixture.storage.Put("/drawings/a.png", GrayPng(550, 8, [](std::uint32_t x, auto) {
                        return static_cast<std::uint8_t>(x < 275 ? 0 : 255);
                      }));
  fixture.Put("b.svg", Svg(1100, 16, "<rect x='100' width='900' height='16'/>"));
  fixture.Start();
  fixture.Settle();
  ASSERT_EQ(fixture.viewer->Shown(), 1U) << (fixture.Lines().empty() ? "" : fixture.Lines().back());
  for (const std::size_t x : {0U, 300U, 549U, 550U, 800U, 1099U}) {
    EXPECT_EQ(fixture.Black(x, 0), x < 550) << x;
    EXPECT_EQ(fixture.Black(x, 15), x < 550) << x;
  }
  fixture.Press(bn::core::Button::kDown);
  fixture.Settle();
  for (const std::size_t x : {0U, 99U, 100U, 600U, 999U, 1000U, 1099U}) {
    EXPECT_EQ(fixture.Black(x, 8), x >= 100 && x < 1000) << x;
  }
  fixture.Press(bn::core::Button::kDown);
  fixture.Settle();
  EXPECT_TRUE(fixture.Black(300, 8));
  EXPECT_FALSE(fixture.Black(800, 8));
}

}  // namespace
