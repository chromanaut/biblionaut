#include "reader/glyph_panel.h"

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "display_fakes.h"
#include "draw/font.h"
#include "font_image.h"

namespace {

using bn::core::DisplayPlane;
using bn::core::RefreshMode;
using bn::reader::GlyphPanel;
using bn::test::FakeDisplay;
using Change = GlyphPanel::Change;
using Op = FakeDisplay::Op;
using Turn = GlyphPanel::Turn;

// A clock that moves on a little every time it is read, so that whatever
// is timed takes some time.
class SteppingClock final : public bn::core::Clock {
 public:
  std::uint64_t NowUs() noexcept override {
    now += step;
    return now;
  }
  std::uint64_t now = 0;
  std::uint64_t step = 10;
};

// A panel 64 wide and 48 high, of three bands, of the panel's four levels,
// and a letter 8 wide and 10 high in full ink, which stands on its baseline
// with its left edge at the pen; and one as large in one level of ink of
// three, which the gray pass makes light gray.
struct Fixture {
  Fixture() {
    bn::test::ImageFace face = bn::test::EmptyFace(0, 0, 20);
    face.glyphs['a'] = bn::test::Block(40, 8, 10, 3);
    face.glyphs['g'] = bn::test::Block(40, 8, 10, 1);
    image = bn::test::FontImageBytes({face});
    EXPECT_EQ(fonts.Open(std::span<const std::uint8_t>(image)), bn::draw::FontStatus::kOk);
    EXPECT_TRUE(fonts.Nearest(bn::draw::FaceRole::kSerif, 0, 20).Find('a', letter));
    EXPECT_TRUE(fonts.Nearest(bn::draw::FaceRole::kSerif, 0, 20).Find('g', gray));
    display.present = true;
    display.levels = 4;
    display.Resize({.width = 64, .height = 48});
    EXPECT_TRUE(panel.Start());
  }

  // One turn in which a single band is written, if there is one to write.
  Turn OneBand() {
    const std::uint64_t now = clock.NowUs();
    return panel.Tick(now, now, false);
  }
  // Turns until the page is shown, with the panel finishing each refresh
  // at once; `hurried`, with something else wanted all the while.
  Turn Finish(bool hurried = false) {
    for (int turn = 0; turn < 1000; ++turn) {
      display.busy = false;
      const std::uint64_t now = clock.NowUs();
      const Turn came = panel.Tick(now, now + 1000, hurried);
      if (came != Turn::kWorking && came != Turn::kWaiting) {
        return came;
      }
    }
    return Turn::kWorking;
  }
  // A page of one glyph, with its left edge at `pen` and its top on row 10,
  // begun.
  void ShowAt(std::int32_t pen, const bn::draw::Glyph& glyph, Change change, GlyphPanel::Press press = {}) {
    panel.Clear();
    panel.Place(glyph, pen, 20);
    panel.Show(clock.NowUs(), change, press);
  }
  // The bands written into `plane` from call `from` on, before the refresh
  // that shows them.
  std::size_t WrittenBefore(DisplayPlane plane, std::size_t from) const {
    std::size_t count = 0;
    for (std::size_t i = from; i < display.calls.size() && display.calls[i].op != Op::kRefresh; ++i) {
      count += display.calls[i].op == Op::kWrite && display.calls[i].plane == plane ? 1 : 0;
    }
    return count;
  }

  std::vector<std::uint8_t> image;
  bn::draw::FontImage fonts;
  bn::draw::Glyph letter;
  bn::draw::Glyph gray;
  SteppingClock clock;
  FakeDisplay display;
  GlyphPanel panel{display, clock, fonts};
};

TEST(GlyphPanel, KeepsAGlyphWithAnyOfItOnThePageAndNoneThatIsWhollyOffIt) {
  Fixture fixture;
  GlyphPanel& panel = fixture.panel;
  const std::int32_t width = panel.PageWidth();
  const std::int32_t height = panel.PageHeight();
  ASSERT_EQ(width, 64);
  ASSERT_EQ(height, 48);
  // Past each edge by all of itself.
  panel.Place(fixture.letter, width, 20);
  panel.Place(fixture.letter, -8, 20);
  panel.Place(fixture.letter, 5, height + 10);
  panel.Place(fixture.letter, 5, 0);
  EXPECT_TRUE(panel.Glyphs().empty());
  // With a column or a row of it on the page.
  panel.Place(fixture.letter, width - 1, 20);
  panel.Place(fixture.letter, -7, 20);
  panel.Place(fixture.letter, 5, height + 9);
  panel.Place(fixture.letter, 5, 1);
  ASSERT_EQ(panel.Glyphs().size(), 4U);
  EXPECT_EQ(panel.Glyphs()[0].x, width - 1);
  EXPECT_EQ(panel.Glyphs()[1].x, -7);
  EXPECT_EQ(panel.Glyphs()[2].y, height - 1);
  EXPECT_EQ(panel.Glyphs()[3].y, -9);
  // And those are shown, as much of each as is on the page.
  panel.Show(fixture.clock.NowUs(), GlyphPanel::Change::kAnew);
  EXPECT_EQ(fixture.Finish(), Turn::kShown);
  EXPECT_EQ(fixture.display.LevelAt(63, 10), 0);
  EXPECT_EQ(fixture.display.LevelAt(0, 10), 0);
  EXPECT_EQ(fixture.display.LevelAt(1, 10), 3);
  EXPECT_EQ(fixture.display.LevelAt(5, 47), 0);
  EXPECT_EQ(fixture.display.LevelAt(5, 0), 0);
  EXPECT_EQ(fixture.display.LevelAt(5, 1), 3);
}

TEST(GlyphPanel, CountsTheGlyphsItHasNoRoomForAndBeginsFromNothingOnceEmptied) {
  Fixture fixture;
  GlyphPanel& panel = fixture.panel;
  for (std::size_t i = 0; i < GlyphPanel::kMostGlyphs + 2; ++i) {
    panel.Place(fixture.letter, 5, 20);
  }
  EXPECT_EQ(panel.Glyphs().size(), GlyphPanel::kMostGlyphs);
  EXPECT_EQ(panel.LeftOut(), 2U);
  panel.Clear();
  EXPECT_TRUE(panel.Glyphs().empty());
  EXPECT_EQ(panel.LeftOut(), 0U);
  panel.Place(fixture.letter, 5, 20);
  EXPECT_EQ(panel.Glyphs().size(), 1U);
  EXPECT_EQ(panel.LeftOut(), 0U);
}

TEST(GlyphPanel, WritesNoMoreOfAPageGivenUpAndShowsItAgainFromItsList) {
  Fixture fixture;
  GlyphPanel& panel = fixture.panel;
  panel.Place(fixture.letter, 5, 20);
  panel.Show(fixture.clock.NowUs(), GlyphPanel::Change::kAnew);
  EXPECT_EQ(fixture.OneBand(), Turn::kWorking);
  EXPECT_TRUE(panel.Writing());
  const std::size_t written = fixture.display.Count(Op::kWrite);
  EXPECT_EQ(written, 2U);  // A band, in both planes.

  panel.GiveUp();
  EXPECT_FALSE(panel.Writing());
  EXPECT_FALSE(panel.WorkWaiting());
  EXPECT_EQ(fixture.OneBand(), Turn::kIdle);
  EXPECT_EQ(fixture.display.Count(Op::kWrite), written);
  EXPECT_EQ(fixture.display.Count(Op::kRefresh), 0U);
  EXPECT_EQ(panel.Glyphs().size(), 1U);

  // Shown again, it is written from its first row.
  panel.Show(fixture.clock.NowUs(), GlyphPanel::Change::kAnew);
  EXPECT_EQ(fixture.OneBand(), Turn::kWorking);
  ASSERT_EQ(fixture.display.calls.size(), 5U);  // The start, and four writes.
  EXPECT_EQ(fixture.display.calls[3].firstRow, 0);
  EXPECT_EQ(fixture.Finish(), Turn::kShown);
  EXPECT_EQ(fixture.display.Count(Op::kRefresh), 1U);
  EXPECT_EQ(fixture.display.LevelAt(5, 10), 0);
  EXPECT_EQ(fixture.display.LevelAt(4, 10), 3);
}

TEST(GlyphPanel, TimesEachPageByItself) {
  Fixture fixture;
  GlyphPanel& panel = fixture.panel;
  panel.Place(fixture.letter, 5, 20);
  panel.Show(fixture.clock.NowUs(), GlyphPanel::Change::kAnew);
  ASSERT_EQ(fixture.Finish(), Turn::kShown);
  const std::uint64_t planes = panel.PlanesUs();
  const std::uint64_t refresh = panel.RefreshUs();
  EXPECT_GT(planes, 0U);
  EXPECT_GT(refresh, 0U);
  // The same page again takes the same turns of this clock.
  panel.Show(fixture.clock.NowUs(), GlyphPanel::Change::kAnew);
  ASSERT_EQ(fixture.Finish(), Turn::kShown);
  EXPECT_EQ(panel.PlanesUs(), planes);
  EXPECT_EQ(panel.RefreshUs(), refresh);
}

TEST(GlyphPanel, DrawsAPictureItsOwnerKeepsAsAGlyphsIsDrawn) {
  Fixture fixture;
  GlyphPanel& panel = fixture.panel;
  // A picture 4 wide and 2 high, a byte into the bytes: its top row in full
  // ink, and of its second row the first pixel and the last.
  const std::array<std::uint8_t, 3> pictures{0x55, 0xFF, 0xC3};
  panel.UseOwnPictures(pictures);
  panel.PlaceOwn(1, 4, 2, 10, 20);
  // One that runs past the end of the bytes, and is not drawn.
  panel.PlaceOwn(2, 4, 2, 30, 20);
  // One with nothing to draw, and one off the page: not kept.
  panel.PlaceOwn(1, 0, 2, 40, 20);
  panel.PlaceOwn(1, 4, 2, panel.PageWidth(), 20);
  ASSERT_EQ(panel.Glyphs().size(), 2U);
  EXPECT_TRUE(panel.Glyphs()[0].own);
  EXPECT_EQ(panel.Glyphs()[0].x, 10);
  EXPECT_EQ(panel.Glyphs()[0].y, 20);
  EXPECT_EQ(panel.Glyphs()[0].width, 4);
  EXPECT_EQ(panel.Glyphs()[0].height, 2);
  // Beside a glyph of the image.
  panel.Place(fixture.letter, 50, 30);
  EXPECT_FALSE(panel.Glyphs()[2].own);
  panel.Show(fixture.clock.NowUs(), GlyphPanel::Change::kAnew);
  EXPECT_EQ(fixture.Finish(), Turn::kShown);
  EXPECT_EQ(fixture.display.LevelAt(10, 20), 0);
  EXPECT_EQ(fixture.display.LevelAt(13, 20), 0);
  EXPECT_EQ(fixture.display.LevelAt(10, 21), 0);
  EXPECT_EQ(fixture.display.LevelAt(11, 21), 3);
  EXPECT_EQ(fixture.display.LevelAt(13, 21), 0);
  EXPECT_EQ(fixture.display.LevelAt(9, 20), 3);
  EXPECT_EQ(fixture.display.LevelAt(14, 20), 3);
  EXPECT_EQ(fixture.display.LevelAt(30, 20), 3);
  EXPECT_EQ(fixture.display.LevelAt(50, 25), 0);
}

TEST(GlyphPanel, ShowsAPageTurnedByAFastRefreshForWhichOnlyTheNewImagePlaneIsWritten) {
  Fixture fixture;
  GlyphPanel& panel = fixture.panel;
  fixture.ShowAt(5, fixture.letter, Change::kAnew);
  ASSERT_EQ(fixture.Finish(), Turn::kShown);
  EXPECT_EQ(panel.Mode(), RefreshMode::kFull);
  EXPECT_STREQ(panel.RefreshName(), "full refresh");

  const std::size_t from = fixture.display.calls.size();
  fixture.ShowAt(30, fixture.letter, Change::kTurn);
  ASSERT_EQ(fixture.Finish(), Turn::kShown);
  EXPECT_EQ(panel.Mode(), RefreshMode::kFast);
  EXPECT_STREQ(panel.RefreshName(), "fast refresh");
  EXPECT_EQ(fixture.WrittenBefore(DisplayPlane::kNew, from), 3U);
  EXPECT_EQ(fixture.WrittenBefore(DisplayPlane::kOld, from), 0U);
  // The page before is gone, and this one is there.
  EXPECT_EQ(fixture.display.LevelAt(5, 12), 3);
  EXPECT_EQ(fixture.display.LevelAt(30, 12), 0);
}

TEST(GlyphPanel, ShowsAPageAnewByAHalfRefreshForWhichBothPlanesAreWritten) {
  Fixture fixture;
  GlyphPanel& panel = fixture.panel;
  fixture.ShowAt(5, fixture.letter, Change::kAnew);
  ASSERT_EQ(fixture.Finish(), Turn::kShown);
  const std::size_t from = fixture.display.calls.size();
  fixture.ShowAt(30, fixture.letter, Change::kAnew);
  ASSERT_EQ(fixture.Finish(), Turn::kShown);
  EXPECT_EQ(panel.Mode(), RefreshMode::kHalf);
  EXPECT_STREQ(panel.RefreshName(), "half refresh");
  EXPECT_EQ(fixture.WrittenBefore(DisplayPlane::kNew, from), 3U);
  EXPECT_EQ(fixture.WrittenBefore(DisplayPlane::kOld, from), 3U);
  EXPECT_EQ(fixture.display.LevelAt(5, 12), 3);
  EXPECT_EQ(fixture.display.LevelAt(30, 12), 0);
}

TEST(GlyphPanel, ShowsTheFirstPageByAFullRefreshAndEveryFifteenthTurnedByAHalfOne) {
  Fixture fixture;
  GlyphPanel& panel = fixture.panel;
  fixture.ShowAt(5, fixture.letter, Change::kTurn);
  ASSERT_EQ(fixture.Finish(), Turn::kShown);
  EXPECT_EQ(panel.Mode(), RefreshMode::kFull);
  ASSERT_EQ(GlyphPanel::kHalfEvery, 15U);
  for (std::uint32_t page = 1; page <= 2 * GlyphPanel::kHalfEvery; ++page) {
    fixture.ShowAt(page % 2 == 0 ? 5 : 30, fixture.letter, Change::kTurn);
    ASSERT_EQ(fixture.Finish(), Turn::kShown);
    EXPECT_EQ(panel.Mode(), page % GlyphPanel::kHalfEvery == 0 ? RefreshMode::kHalf : RefreshMode::kFast) << page;
  }
}

TEST(GlyphPanel, LeavesNoGrayOfThePageBeforeOnAPageTurnedByAFastRefresh) {
  Fixture fixture;
  GlyphPanel& panel = fixture.panel;
  fixture.ShowAt(5, fixture.gray, Change::kAnew);
  ASSERT_EQ(fixture.Finish(), Turn::kShown);
  ASSERT_TRUE(panel.GrayShown());
  EXPECT_EQ(fixture.display.LevelAt(5, 12), 2);
  // The gray pass left its marks in the planes, and the page is written
  // into the old-image one again.
  EXPECT_TRUE(panel.OldPlaneWritten());

  // A gray where there was white, and white where there was a gray.
  fixture.ShowAt(30, fixture.gray, Change::kTurn);
  ASSERT_EQ(fixture.Finish(), Turn::kShown);
  EXPECT_EQ(panel.Mode(), RefreshMode::kFast);
  EXPECT_EQ(fixture.display.LevelAt(5, 12), 3);
  EXPECT_EQ(fixture.display.LevelAt(30, 12), 2);
  // Black where there was a gray.
  fixture.ShowAt(30, fixture.letter, Change::kTurn);
  ASSERT_EQ(fixture.Finish(), Turn::kShown);
  EXPECT_EQ(panel.Mode(), RefreshMode::kFast);
  EXPECT_EQ(fixture.display.LevelAt(30, 12), 0);
  EXPECT_EQ(fixture.display.LevelAt(5, 12), 3);
}

TEST(GlyphPanel, WritesTheOldImagePlaneAgainOnceSwitchedOffAfterAFastRefresh) {
  Fixture fixture;
  GlyphPanel& panel = fixture.panel;
  // Pages with no gray, so the voltages are switched off at the end of each
  // refresh; and this panel then puts its planes back as they were.
  fixture.ShowAt(5, fixture.letter, Change::kAnew);
  ASSERT_EQ(fixture.Finish(), Turn::kShown);
  EXPECT_FALSE(panel.OldPlaneWritten());  // Both were written for the full refresh.
  fixture.ShowAt(30, fixture.letter, Change::kTurn);
  ASSERT_EQ(fixture.Finish(), Turn::kShown);
  EXPECT_EQ(panel.Mode(), RefreshMode::kFast);
  EXPECT_TRUE(panel.OldPlaneWritten());
  fixture.ShowAt(50, fixture.letter, Change::kTurn);
  ASSERT_EQ(fixture.Finish(), Turn::kShown);
  EXPECT_EQ(panel.Mode(), RefreshMode::kFast);
  EXPECT_EQ(fixture.display.LevelAt(5, 12), 3);
  EXPECT_EQ(fixture.display.LevelAt(30, 12), 3);
  EXPECT_EQ(fixture.display.LevelAt(50, 12), 0);
}

TEST(GlyphPanel, WritesTheOldImagePlaneAgainOnAPanelThatCopiesItsPlanesOnlyAfterTheGrayPass) {
  Fixture fixture;
  fixture.display.keeping = bn::core::PlaneKeeping::kCopying;
  GlyphPanel& panel = fixture.panel;
  // Switched off at the end of each fast refresh, which on this panel
  // leaves the page in both planes.
  fixture.ShowAt(5, fixture.letter, Change::kAnew);
  ASSERT_EQ(fixture.Finish(), Turn::kShown);
  fixture.ShowAt(30, fixture.letter, Change::kTurn);
  ASSERT_EQ(fixture.Finish(), Turn::kShown);
  EXPECT_EQ(panel.Mode(), RefreshMode::kFast);
  EXPECT_FALSE(panel.OldPlaneWritten());
  fixture.ShowAt(50, fixture.letter, Change::kTurn);
  ASSERT_EQ(fixture.Finish(), Turn::kShown);
  EXPECT_FALSE(panel.OldPlaneWritten());
  EXPECT_EQ(fixture.display.LevelAt(30, 12), 3);
  EXPECT_EQ(fixture.display.LevelAt(50, 12), 0);
  // The gray pass leaves its marks in the planes on this panel too.
  fixture.ShowAt(5, fixture.gray, Change::kTurn);
  ASSERT_EQ(fixture.Finish(), Turn::kShown);
  ASSERT_TRUE(panel.GrayShown());
  EXPECT_TRUE(panel.OldPlaneWritten());
  fixture.ShowAt(30, fixture.letter, Change::kTurn);
  ASSERT_EQ(fixture.Finish(), Turn::kShown);
  EXPECT_EQ(panel.Mode(), RefreshMode::kFast);
  EXPECT_EQ(fixture.display.LevelAt(5, 12), 3);
  EXPECT_EQ(fixture.display.LevelAt(30, 12), 0);
  EXPECT_EQ(fixture.display.LevelAt(50, 12), 3);
}

TEST(GlyphPanel, ShowsAPageByAHalfRefreshWhereTheOldImagePlaneWasNotWrittenAgain) {
  Fixture fixture;
  GlyphPanel& panel = fixture.panel;
  fixture.ShowAt(5, fixture.gray, Change::kAnew);
  // Until the gray pass is over, and the old-image plane is to be written.
  Turn came = Turn::kWorking;
  for (int turn = 0; turn < 1000 && fixture.display.Count(Op::kGrayRefresh) == 0; ++turn) {
    fixture.display.busy = false;
    came = fixture.OneBand();
  }
  ASSERT_EQ(fixture.display.Count(Op::kGrayRefresh), 1U);
  fixture.display.busy = false;
  came = fixture.OneBand();
  ASSERT_EQ(came, Turn::kWorking);
  ASSERT_TRUE(panel.WorkWaiting());

  // The page is emptied before that is done.
  const std::size_t writes = fixture.display.Count(Op::kWrite);
  fixture.ShowAt(30, fixture.letter, Change::kTurn);
  ASSERT_EQ(fixture.Finish(), Turn::kShown);
  EXPECT_EQ(panel.Mode(), RefreshMode::kHalf);
  EXPECT_EQ(fixture.display.Count(Op::kWrite), writes + 6);  // Three bands into each plane.
  EXPECT_EQ(fixture.display.LevelAt(5, 12), 3);
  EXPECT_EQ(fixture.display.LevelAt(30, 12), 0);
}

TEST(GlyphPanel, WritesTheOldImagePlaneAgainWithNothingButThePageShown) {
  // Each way of changing the list while the old-image plane is to be
  // written again with the page in it.
  for (const bool emptied : {true, false}) {
    Fixture fixture;
    GlyphPanel& panel = fixture.panel;
    fixture.ShowAt(5, fixture.gray, Change::kAnew);
    for (int turn = 0; turn < 1000 && fixture.display.Count(Op::kGrayRefresh) == 0; ++turn) {
      fixture.display.busy = false;
      static_cast<void>(fixture.OneBand());
    }
    fixture.display.busy = false;
    ASSERT_EQ(fixture.OneBand(), Turn::kWorking);
    const std::size_t writes = fixture.display.Count(Op::kWrite);
    if (emptied) {
      panel.Clear();
    } else {
      panel.Place(fixture.letter, 30, 20);
    }
    // Nothing more is written, and the page after is shown by a half
    // refresh.
    EXPECT_EQ(fixture.OneBand(), Turn::kIdle) << emptied;
    EXPECT_FALSE(panel.WorkWaiting()) << emptied;
    EXPECT_EQ(fixture.display.Count(Op::kWrite), writes) << emptied;
    panel.Show(fixture.clock.NowUs(), Change::kTurn);
    ASSERT_EQ(fixture.Finish(), Turn::kShown);
    EXPECT_EQ(panel.Mode(), RefreshMode::kHalf) << emptied;
  }
}

TEST(GlyphPanel, TurnsByAFastRefreshAfterAPageWhoseGraysWereGivenUp) {
  Fixture fixture;
  GlyphPanel& panel = fixture.panel;
  fixture.ShowAt(5, fixture.gray, Change::kAnew);
  ASSERT_EQ(fixture.Finish(true), Turn::kShown);
  EXPECT_FALSE(panel.GrayShown());
  EXPECT_STREQ(panel.GrayNote(), "something else was asked for");
  EXPECT_EQ(fixture.display.LevelAt(5, 12), 0);  // Left black.
  fixture.ShowAt(30, fixture.gray, Change::kTurn);
  ASSERT_EQ(fixture.Finish(true), Turn::kShown);
  EXPECT_EQ(panel.Mode(), RefreshMode::kFast);
  // Switched off after a fast refresh, which this panel undoes.
  EXPECT_TRUE(panel.OldPlaneWritten());
  fixture.ShowAt(50, fixture.letter, Change::kTurn);
  ASSERT_EQ(fixture.Finish(), Turn::kShown);
  EXPECT_EQ(panel.Mode(), RefreshMode::kFast);
  EXPECT_EQ(fixture.display.LevelAt(5, 12), 3);
  EXPECT_EQ(fixture.display.LevelAt(30, 12), 3);
  EXPECT_EQ(fixture.display.LevelAt(50, 12), 0);
}

TEST(GlyphPanel, WritesTheOldImagePlaneOnlyOnceTheVoltagesAreOff) {
  Fixture fixture;
  GlyphPanel& panel = fixture.panel;
  fixture.ShowAt(5, fixture.gray, Change::kAnew);
  ASSERT_EQ(fixture.Finish(true), Turn::kShown);
  // A page turned, its grays given up for a press: the voltages are
  // switched off at once, which takes the panel a moment.
  fixture.ShowAt(30, fixture.gray, Change::kTurn);
  const std::size_t offs = fixture.display.Count(Op::kPowerOff);
  for (int turn = 0; turn < 1000 && fixture.display.Count(Op::kPowerOff) == offs; ++turn) {
    fixture.display.busy = false;
    const std::uint64_t now = fixture.clock.NowUs();
    static_cast<void>(panel.Tick(now, now + 1000, true));
  }
  ASSERT_EQ(fixture.display.Count(Op::kPowerOff), offs + 1);
  ASSERT_TRUE(fixture.display.busy);
  const std::size_t writes = fixture.display.Count(Op::kWrite);
  const std::uint64_t now = fixture.clock.NowUs();
  EXPECT_EQ(panel.Tick(now, now + 1000, true), Turn::kWaiting);
  EXPECT_EQ(fixture.display.Count(Op::kWrite), writes);
  EXPECT_EQ(fixture.display.refused, 0);
  ASSERT_EQ(fixture.Finish(true), Turn::kShown);
  EXPECT_TRUE(panel.OldPlaneWritten());
  EXPECT_EQ(fixture.display.Count(Op::kWrite), writes + 3);
}

TEST(GlyphPanel, TimesAPageFromThePressItWasAskedFor) {
  Fixture fixture;
  GlyphPanel& panel = fixture.panel;
  fixture.ShowAt(5, fixture.letter, Change::kAnew);
  ASSERT_EQ(fixture.Finish(), Turn::kShown);
  EXPECT_EQ(panel.PressToRefreshUs(), 0U);
  EXPECT_EQ(panel.PressToShownUs(), 0U);

  // Pressed 5 ms before the page is begun.
  const std::uint64_t pressed = fixture.clock.NowUs();
  fixture.clock.now += 5000;
  fixture.ShowAt(30, fixture.letter, Change::kTurn, {.atUs = pressed, .button = bn::core::Button::kDown});
  ASSERT_EQ(fixture.Finish(), Turn::kShown);
  EXPECT_GT(panel.PressToRefreshUs(), 5000U);
  EXPECT_GT(panel.PressToShownUs(), panel.PressToRefreshUs());
}

}  // namespace
