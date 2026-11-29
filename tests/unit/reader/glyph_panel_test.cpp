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

using bn::reader::GlyphPanel;
using bn::test::FakeDisplay;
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

// A panel 64 wide and 48 high, of three bands, and a letter 8 wide and 10
// high in full ink, which stands on its baseline with its left edge at the
// pen.
struct Fixture {
  Fixture() {
    bn::test::ImageFace face = bn::test::EmptyFace(0, 0, 20);
    face.glyphs['a'] = bn::test::Block(40, 8, 10, 3);
    image = bn::test::FontImageBytes({face});
    EXPECT_EQ(fonts.Open(std::span<const std::uint8_t>(image)), bn::draw::FontStatus::kOk);
    EXPECT_TRUE(fonts.Nearest(bn::draw::FaceRole::kSerif, 0, 20).Find('a', letter));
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
  // at once.
  Turn Finish() {
    for (int turn = 0; turn < 1000; ++turn) {
      display.busy = false;
      const std::uint64_t now = clock.NowUs();
      const Turn came = panel.Tick(now, now + 1000, false);
      if (came != Turn::kWorking && came != Turn::kWaiting) {
        return came;
      }
    }
    return Turn::kWorking;
  }

  std::vector<std::uint8_t> image;
  bn::draw::FontImage fonts;
  bn::draw::Glyph letter;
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
  panel.Show(fixture.clock.NowUs());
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
  panel.Show(fixture.clock.NowUs());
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
  panel.Show(fixture.clock.NowUs());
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
  panel.Show(fixture.clock.NowUs());
  ASSERT_EQ(fixture.Finish(), Turn::kShown);
  const std::uint64_t planes = panel.PlanesUs();
  const std::uint64_t refresh = panel.RefreshUs();
  EXPECT_GT(planes, 0U);
  EXPECT_GT(refresh, 0U);
  // The same page again takes the same turns of this clock.
  panel.Show(fixture.clock.NowUs());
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
  panel.Show(fixture.clock.NowUs());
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

}  // namespace
