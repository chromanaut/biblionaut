#include "reader/library_screen.h"

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "core/byte_map.h"
#include "core/input.h"
#include "reader/desk.h"
#include "viewer_fixture.h"

namespace {

using bn::core::Button;
using bn::core::InputEventKind;

struct Library {
  bn::test::viewer::Fixture device;
  bn::core::MemoryByteMap map{device.image};
  bn::reader::Desk desk{device.planes, device.clock, map};
  std::vector<std::string> books{"Emma.epub", "Persuasion.EPUB"};
  bn::reader::LibraryScreen screen{desk, device.clock, device.stream};

  void Press(Button button) {
    screen.OnInput({.button = button, .kind = InputEventKind::kPress});
    screen.OnInput({.button = button, .kind = InputEventKind::kRelease});
  }

  void Settle() {
    for (int turn = 0; turn < 5000; ++turn) {
      device.display.busy = false;
      screen.Tick();
      if (screen.Idle() || screen.Done() || screen.Resting()) {
        return;
      }
    }
    FAIL() << "library did not settle";
  }
};

TEST(LibraryScreen, QueuesPressesDuringRefreshAndReturnsTheChosenIndex) {
  Library library;
  ASSERT_TRUE(library.desk.Start(library.device.stream, "library"));
  library.screen.Enter(library.books, 1, 8, false, true);
  EXPECT_EQ(library.screen.List().Mark(), 1U);
  EXPECT_EQ(library.screen.List().Source().MenuTextAt(0, 1).label, "Persuasion");
  library.Press(Button::kDown);
  library.Press(Button::kConfirm);
  library.Settle();
  EXPECT_TRUE(library.screen.Done());
  EXPECT_EQ(library.screen.Chosen(), 0U);
  EXPECT_TRUE(library.desk.panel.Glyphs().empty());
  EXPECT_EQ(library.desk.fonts.Held(), 0U);
}

TEST(LibraryScreen, OnlyOffersBackWithAnOpenBook) {
  Library library;
  ASSERT_TRUE(library.desk.Start(library.device.stream, "library"));
  library.screen.Enter(library.books, 0, 8, true, false);
  EXPECT_TRUE(library.screen.Spots().parts.back);
  library.Press(Button::kBack);
  library.Settle();
  ASSERT_TRUE(library.screen.Done());
  EXPECT_FALSE(library.screen.Chosen());

  library.screen.Enter(library.books, {}, 8, true, false);
  EXPECT_FALSE(library.screen.Spots().parts.back);
  library.Press(Button::kBack);
  library.Settle();
  ASSERT_TRUE(library.screen.Idle());
  EXPECT_FALSE(library.screen.Done());
  const auto& parts = library.screen.Spots().parts;
  ASSERT_GE(parts.count, 2U);
  const auto y = (parts.rows[1].top + parts.rows[1].bottom) * 500 / library.desk.panel.PageHeight();
  library.screen.OnInput({.kind = InputEventKind::kTouch, .across = 500, .down = static_cast<std::uint16_t>(y)});
  library.Settle();
  EXPECT_TRUE(library.screen.Done());
  EXPECT_EQ(library.screen.Chosen(), 1U);
}

TEST(LibraryScreen, ShowsTheSleepBandOnceBeforePuttingThePanelToSleep) {
  using Op = bn::test::FakeDisplay::Op;
  Library library;
  ASSERT_TRUE(library.desk.Start(library.device.stream, "library"));
  library.screen.Enter(library.books, 0, 8, false, true);
  library.Settle();
  const auto& display = library.device.display;
  const auto awake = display.shownLevels;
  const auto refreshes = display.Count(Op::kRefresh);

  library.screen.Sleep();
  library.screen.Tick();
  EXPECT_FALSE(library.screen.Resting());
  EXPECT_EQ(display.Count(Op::kSleep), 0U);
  library.screen.Sleep();
  library.Press(Button::kConfirm);
  library.Settle();
  EXPECT_TRUE(library.screen.Resting());
  EXPECT_FALSE(library.screen.Chosen());
  EXPECT_NE(display.shownLevels, awake);
  EXPECT_EQ(display.Count(Op::kRefresh), refreshes + 1);
  EXPECT_EQ(display.Count(Op::kSleep), 1U);
  EXPECT_EQ(display.refused, 0);
}

TEST(LibraryScreen, CanRestIfTheSleepBandFailsToRefresh) {
  Library library;
  ASSERT_TRUE(library.desk.Start(library.device.stream, "library"));
  library.screen.Enter(library.books, 0, 8, false, true);
  library.Settle();
  library.device.display.failWrites = true;
  library.screen.Sleep();
  library.Settle();
  EXPECT_TRUE(library.screen.Resting());
  EXPECT_FALSE(library.screen.WorkWaiting());
}

TEST(LibraryScreen, PagesThroughALongListAndSleepsWithoutChoosing) {
  Library library;
  library.books.resize(40, "Novel.epub");
  ASSERT_TRUE(library.desk.Start(library.device.stream, "library"));
  library.screen.Enter(library.books, {}, 8, false, false);
  const std::size_t second = library.screen.Spots().after;
  ASSERT_GT(second, 0U);
  library.Press(Button::kRight);
  library.Settle();
  EXPECT_EQ(library.screen.List().Mark(), second);
  library.Press(Button::kConfirm);
  library.screen.Sleep();
  library.Settle();
  EXPECT_TRUE(library.screen.Resting());
  EXPECT_FALSE(library.screen.Chosen());
}

}  // namespace
