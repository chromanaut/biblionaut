#include "ui/glyph_panel.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <utility>
#include <vector>

#include "clock_fakes.h"
#include "display_fakes.h"
#include "draw/font.h"
#include "font_image.h"
#include "hw/plane_controller.h"
#include "hw/plane_panel.h"
#include "panel_pixels.h"

namespace {

using bn::core::RefreshMode;
using bn::hw::DisplayPlane;
using bn::test::FakeDisplay;
using bn::test::OnPanel;
using bn::test::SteppingClock;
using bn::ui::GlyphPanel;
using Change = GlyphPanel::Change;
using Op = FakeDisplay::Op;
using Turn = GlyphPanel::Turn;

// A panel of 64 by 48 pixels, which is three bands, with the given turn and
// levels: a bn::hw::PlanePanel over a controller that stays busy after each
// refresh until the test clears `display.busy`. Three glyphs have their left
// edge at the pen and their bottom row on the baseline:
//   - `letter`, 8 by 10 pixels of black;
//   - `gray`, 8 by 10 pixels of light gray;
//   - `mixed`, 7 by 9 pixels with every level of ink, which looks different if it
//     is turned or mirrored.
struct Fixture {
  static constexpr std::uint8_t kMixedWidth = 7;
  static constexpr std::uint8_t kMixedHeight = 9;
  // The ink of a pixel of `mixed`.
  static std::uint8_t MixedInk(std::size_t x, std::size_t y) { return static_cast<std::uint8_t>((x + (y / 2)) % 4); }

  explicit Fixture(bn::core::PanelTurn turn = bn::core::PanelTurn::kNone, std::uint32_t levels = 4) {
    bn::test::ImageFace face = bn::test::EmptyFace(0, 0, 20);
    face.glyphs['a'] = bn::test::Block(40, 8, 10, 3);
    face.glyphs['g'] = bn::test::Block(40, 8, 10, 1);
    bn::test::ImageGlyph& mottled = face.glyphs['m'] = bn::test::Block(40, kMixedWidth, kMixedHeight, 0);
    for (std::size_t i = 0; i < mottled.ink.size(); ++i) {
      mottled.ink[i] = MixedInk(i % kMixedWidth, i / kMixedWidth);
    }
    image = bn::test::FontImageBytes({face});
    EXPECT_EQ(fonts.Open(std::span<const std::uint8_t>(image)), bn::draw::FontStatus::kOk);
    EXPECT_TRUE(fonts.Nearest(bn::draw::FaceRole::kSerif, 0, 20).Find('a', letter));
    EXPECT_TRUE(fonts.Nearest(bn::draw::FaceRole::kSerif, 0, 20).Find('g', gray));
    EXPECT_TRUE(fonts.Nearest(bn::draw::FaceRole::kSerif, 0, 20).Find('m', mixed));
    display.present = true;
    display.turn = turn;
    display.levels = levels;
    display.Resize({.width = 64, .height = 48});
    EXPECT_TRUE(panel.Start());
  }

  // Runs one turn of the panel, which writes at most one band.
  Turn OneBand() {
    const std::uint64_t now = clock.NowUs();
    return panel.Tick(now, false);
  }
  // Runs turns of the panel until it has nothing more to do, and ends each
  // refresh immediately. Passes `hurried` to every Tick().
  Turn Finish(bool hurried = false) {
    for (int turn = 0; turn < 1000; ++turn) {
      display.busy = false;
      const std::uint64_t now = clock.NowUs();
      const Turn came = panel.Tick(now + 1000, hurried);
      if (came != Turn::kWorking && came != Turn::kWaiting) {
        return came;
      }
    }
    return Turn::kWorking;
  }
  // Begins showing a page of one glyph, with its left edge at `pen` and its top
  // on row 10.
  void ShowAt(std::int32_t pen, const bn::draw::Glyph& glyph, Change change, GlyphPanel::Press press = {}) {
    panel.Clear();
    panel.Place(glyph, pen, 20);
    panel.Show(change, press);
  }
  // Counts the bands written into `plane` from call `from` onward, before the
  // refresh that shows them.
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
  bn::draw::Glyph mixed;
  SteppingClock clock;
  FakeDisplay display;
  bn::hw::PlanePanel planes{display, clock};
  GlyphPanel panel{planes, clock, fonts};
};

TEST(GlyphPanel, KeepsThePlacementBudgetAcrossAnImport) {
  Fixture fixture;
  GlyphPanel panel(fixture.planes, fixture.clock, fixture.fonts);
  panel.LimitPlacements(5);
  ASSERT_TRUE(panel.Start());
  const auto fill = [&] {
    for (unsigned i = 0; i < 6; ++i) {
      panel.Place(fixture.letter, 5, 20);
    }
    EXPECT_EQ(panel.Glyphs().size(), 5U);
    EXPECT_EQ(panel.LeftOut(), 1U);
  };
  fill();
  panel.GiveBackMemory();
  panel.LimitPlacements(3);
  ASSERT_TRUE(panel.TakeMemoryBack());
  fill();
}

TEST(GlyphPanel, TracksThePageTextThroughCutsAndClears) {
  struct Source final : GlyphPanel::GlyphSource {
    std::size_t count = 0;
    void Resolve(const bn::draw::FontImage&, std::span<GlyphPanel::Placed>) noexcept override {
      count = PageTextCount();
    }
    std::span<const std::uint8_t> Picture(std::uint32_t) const noexcept override { return {}; }
  } source;
  Fixture fixture;
  auto& panel = fixture.panel;
  panel.UseGlyphSource(source);
  panel.Place(fixture.letter, 5, 20);
  panel.Place(fixture.letter, 15, 40);
  panel.Place(fixture.letter, 25, 20);
  panel.EndPageText();
  panel.Place(fixture.letter, 35, 20);
  panel.MarkPassing(2);
  panel.Place(fixture.letter, 45, 20);
  panel.LeaveOutPassing();
  panel.LeaveOutFrom(25);
  panel.Show(Change::kAnew);
  ASSERT_EQ(fixture.Finish(), Turn::kShown);
  EXPECT_EQ(panel.Glyphs().size(), 2U);
  EXPECT_EQ(source.count, 1U);
  panel.Clear();
  panel.Place(fixture.letter, 5, 20);
  panel.Show(Change::kAnew);
  ASSERT_EQ(fixture.Finish(), Turn::kShown);
  EXPECT_EQ(source.count, 0U);
}

TEST(GlyphPanel, KeepsAGlyphHandleBesideAnImageOffsetUntilResolution) {
  struct Source final : GlyphPanel::GlyphSource {
    std::span<const std::uint8_t> bytes;
    std::optional<std::uint32_t> Handle(const bn::draw::Glyph& glyph) noexcept override {
      if (glyph.face == 1) {
        return glyph.index;
      }
      return std::nullopt;
    }
    void Resolve(const bn::draw::FontImage&, std::span<GlyphPanel::Placed> page) noexcept override {
      ASSERT_EQ(page.size(), 2U);
      EXPECT_EQ(page[0].kind, GlyphPanel::Placed::Kind::kStored);
      EXPECT_EQ(page[0].picture, 0U);
      EXPECT_EQ(page[1].kind, GlyphPanel::Placed::Kind::kGlyph);
    }
    std::span<const std::uint8_t> Picture(std::uint32_t handle) const noexcept override {
      EXPECT_EQ(handle, 0U);
      return bytes;
    }
  } source;
  Fixture fixture;
  source.bytes = fixture.gray.picture;
  auto measured = fixture.letter;
  measured.face = 1;
  measured.index = 0;
  auto& panel = fixture.panel;
  panel.UseGlyphSource(source);
  panel.Place(measured, 5, 20);
  panel.Place(fixture.letter, 25, 20);
  panel.Show(Change::kAnew);
  ASSERT_EQ(fixture.Finish(), Turn::kShown);
  EXPECT_EQ(fixture.display.LevelAt(5, 12), 2);
  EXPECT_EQ(fixture.display.LevelAt(25, 12), 0);
}

TEST(GlyphPanel, ResolvesStoredPicturesOnceAcrossPreparationAndBothPasses) {
  struct Source final : GlyphPanel::GlyphSource {
    std::span<const std::uint8_t> bytes;
    unsigned calls = 0;
    void Resolve(const bn::draw::FontImage&, std::span<GlyphPanel::Placed> page) noexcept override {
      ++calls;
      if (!page.empty()) {
        page.front().kind = GlyphPanel::Placed::Kind::kStored;
        page.front().picture = 0;
      }
    }
    std::span<const std::uint8_t> Picture(std::uint32_t) const noexcept override { return bytes; }
  } source;
  Fixture fixture;
  source.bytes = fixture.gray.picture;
  GlyphPanel& panel = fixture.panel;
  panel.UseGlyphSource(source);
  fixture.ShowAt(5, fixture.letter, Change::kAnew);
  ASSERT_EQ(fixture.Finish(), Turn::kShown);
  EXPECT_EQ(source.calls, 1U);
  EXPECT_EQ(fixture.display.LevelAt(5, 12), 2);
  panel.Clear();
  panel.Place(fixture.letter, 20, 20);
  panel.Place(fixture.letter, 35, 20);
  ASSERT_TRUE(panel.Prepare());
  EXPECT_EQ(source.calls, 2U);
  panel.Show(Change::kTurn);
  ASSERT_EQ(fixture.Finish(), Turn::kShown);
  EXPECT_EQ(source.calls, 2U);
  EXPECT_EQ(fixture.display.LevelAt(20, 12), 2);
  EXPECT_EQ(fixture.display.LevelAt(35, 12), 0);
  source.bytes = {};
  fixture.ShowAt(5, fixture.letter, Change::kTurn);
  ASSERT_EQ(fixture.Finish(), Turn::kShown);
  EXPECT_EQ(source.calls, 3U);
  EXPECT_EQ(fixture.display.LevelAt(5, 12), 0);
  EXPECT_EQ(fixture.display.LevelAt(6, 12), 3);
  EXPECT_EQ(fixture.display.LevelAt(12, 12), 0);
}

TEST(GlyphPanel, ProtectsBorrowedInkAcrossListChangesAndReclaimsItOnClear) {
  struct Source final : GlyphPanel::GlyphSource {
    std::span<std::uint8_t> ink;
    void Resolve(const bn::draw::FontImage&, std::span<GlyphPanel::Placed> page) noexcept override {
      if (ink.empty()) {
        ink = SpareInk().Take(20);
        ASSERT_EQ(ink.size(), 20U);
        for (auto& byte : ink) {
          byte = 0x55;
        }
        page.front().kind = GlyphPanel::Placed::Kind::kStored;
      }
      EXPECT_EQ(SpareInk().Used(), 20U);
    }
    void Clear() noexcept override { ink = {}; }
    std::span<const std::uint8_t> Picture(std::uint32_t) const noexcept override { return ink; }
  } source;
  Fixture fixture;
  auto& panel = fixture.panel;
  panel.UseGlyphSource(source);
  fixture.ShowAt(5, fixture.letter, Change::kAnew);
  ASSERT_EQ(fixture.Finish(), Turn::kShown);
  EXPECT_EQ(fixture.display.LevelAt(5, 12), 2);
  // The 20 bytes take the space of two entries of 12 bytes.
  for (std::size_t i = 1; i < GlyphPanel::kMostGlyphs; ++i) {
    panel.Place(fixture.letter, 25, 20);
  }
  EXPECT_EQ(panel.LeftOut(), 2U);
  ASSERT_TRUE(panel.Prepare());
  panel.Show(Change::kTurn);
  ASSERT_EQ(fixture.Finish(), Turn::kShown);
  EXPECT_EQ(fixture.display.LevelAt(5, 12), 2);
  panel.GiveBackMemory();
  EXPECT_TRUE(source.ink.empty());
  ASSERT_TRUE(panel.TakeMemoryBack());
  for (std::size_t i = 0; i < GlyphPanel::kMostGlyphs; ++i) {
    panel.Place(fixture.letter, 25, 20);
  }
  EXPECT_EQ(panel.LeftOut(), 0U);
}

TEST(GlyphPanel, ReservesTheCurrentPlacementBeforeLendingSpaceToItsHandle) {
  struct Source final : GlyphPanel::GlyphSource {
    std::uint64_t* value = nullptr;
    std::optional<std::uint32_t> Handle(const bn::draw::Glyph&) noexcept override {
      if (!value) {
        value = SpareInk().Create<std::uint64_t>();
        if (value) {
          *value = 123;
        }
      }
      return std::nullopt;
    }
    void Resolve(const bn::draw::FontImage&, std::span<GlyphPanel::Placed>) noexcept override {}
    void Clear() noexcept override { value = nullptr; }
    std::span<const std::uint8_t> Picture(std::uint32_t) const noexcept override { return {}; }
  } source;
  Fixture fixture;
  auto& panel = fixture.panel;
  for (std::size_t i = 0; i < GlyphPanel::kMostGlyphs - 2; ++i) {
    panel.Place(fixture.letter, 25, 20);
  }
  panel.UseGlyphSource(source);
  panel.Place(fixture.letter, 25, 20);
  ASSERT_NE(source.value, nullptr);
  panel.Place(fixture.letter, 25, 20);
  EXPECT_EQ(panel.LeftOut(), 1U);
  EXPECT_EQ(*source.value, 123U);
  panel.Clear();
  // With only one entry left, the source must get no bytes.
  for (std::size_t i = 0; i < GlyphPanel::kMostGlyphs - 1; ++i) {
    panel.PlaceInk({.width = 1, .height = 1});
  }
  panel.Place(fixture.letter, 25, 20);
  EXPECT_EQ(source.value, nullptr);
  EXPECT_EQ(panel.LeftOut(), 0U);
  EXPECT_EQ(panel.Glyphs().size(), GlyphPanel::kMostGlyphs);
}

TEST(GlyphPanel, SpendsIdleRefreshTurnsOnGlyphsAndDropsAbandonedWork) {
  struct Source final : GlyphPanel::GlyphSource {
    std::span<const std::uint8_t> bytes;
    unsigned steps = 0;
    unsigned left = 0;
    void Resolve(const bn::draw::FontImage&, std::span<GlyphPanel::Placed> page) noexcept override {
      left = 2;
      for (auto& glyph : page) {
        glyph.kind = GlyphPanel::Placed::Kind::kStored;
        glyph.picture = 1;
      }
    }
    std::span<const std::uint8_t> Picture(std::uint32_t handle) const noexcept override {
      return handle == 1 ? bytes : std::span<const std::uint8_t>{};
    }
    bool WorkWaiting() const noexcept override { return left != 0; }
    void Step() noexcept override {
      ++steps;
      --left;
    }
    void Clear() noexcept override { left = 0; }
    void GiveBackMemory() noexcept override {
      EXPECT_EQ(left, 0U);
      bytes = {};
    }
  } source;
  Fixture fixture;
  source.bytes = fixture.gray.picture;
  auto& panel = fixture.panel;
  panel.UseGlyphSource(source);
  fixture.ShowAt(5, fixture.letter, Change::kAnew);
  // OneBand() leaves no time for a step of the source, but WorkWaiting() must
  // still be true, so that the loop does not pause.
  for (int i = 0; i < 20 && !fixture.display.busy; ++i) {
    fixture.OneBand();
  }
  ASSERT_TRUE(fixture.display.busy);
  ASSERT_EQ(source.steps, 0U);
  EXPECT_TRUE(panel.WorkWaiting());
  EXPECT_EQ(panel.Tick(fixture.clock.NowUs() + 1000, false), Turn::kWorking);
  EXPECT_EQ(source.steps, 1U);
  EXPECT_TRUE(panel.WorkWaiting());
  EXPECT_EQ(panel.Tick(fixture.clock.NowUs() + 1000, false), Turn::kWorking);
  EXPECT_EQ(source.steps, 2U);
  EXPECT_FALSE(panel.WorkWaiting());
  ASSERT_EQ(fixture.Finish(), Turn::kShown);
  EXPECT_EQ(fixture.display.LevelAt(5, 12), 2);

  panel.Clear();
  panel.Place(fixture.letter, 20, 20);
  ASSERT_TRUE(panel.Prepare());
  ASSERT_EQ(fixture.Finish(), Turn::kIdle);
  EXPECT_FALSE(panel.WorkWaiting());
  EXPECT_EQ(source.left, 2U);
  panel.Clear();
  EXPECT_EQ(source.left, 0U);
  EXPECT_EQ(source.steps, 2U);
  EXPECT_FALSE(source.bytes.empty());

  panel.Place(fixture.letter, 20, 20);
  ASSERT_TRUE(panel.Prepare());
  ASSERT_EQ(source.left, 2U);
  panel.GiveBackMemory();
  EXPECT_TRUE(source.bytes.empty());
  EXPECT_EQ(source.steps, 2U);
}

TEST(GlyphPanel, OnlyBandsThatReachRoundedCornersNeedAnInset) {
  Fixture square;
  EXPECT_EQ(square.panel.SafeHorizontalInset(0, 48), 0);

  // The size and turn of the Eegoread A4's panel.
  FakeDisplay display;
  display.present = true;
  display.turn = bn::core::PanelTurn::kClockwise;
  display.Resize({.width = 768, .height = 552, .cornerRadius = 64});
  bn::hw::PlanePanel planes(display, square.clock);
  GlyphPanel panel(planes, square.clock, square.fonts);
  ASSERT_TRUE(panel.Start());
  EXPECT_EQ(panel.PageWidth(), 552);
  EXPECT_EQ(panel.PageHeight(), 768);
  EXPECT_EQ(panel.SafeHorizontalInset(0, 1), 64);
  EXPECT_EQ(panel.SafeHorizontalInset(767, 1), 64);
  // Eight pixels from the edge, the corner cuts off just over 33 pixels.
  EXPECT_EQ(panel.SafeHorizontalInset(8, 30), 34);
  EXPECT_EQ(panel.SafeHorizontalInset(730, 30), 34);
  EXPECT_EQ(panel.SafeHorizontalInset(64, 640), 0);
  EXPECT_EQ(panel.SafeHorizontalInset(64, 641), 1);
  EXPECT_EQ(panel.SafeHorizontalInset(0, 768), 64);
  EXPECT_EQ(panel.SafeHorizontalInset(0, 0), 0);
  EXPECT_EQ(panel.SafeHorizontalInset(-10, 10), 0);
  EXPECT_EQ(panel.SafeHorizontalInset(-10, 11), 64);
  EXPECT_EQ(panel.SafeHorizontalInset(768, 1), 0);
  EXPECT_EQ(panel.SafeHorizontalInset(400, INT32_MAX), 64);

  // The corners do not limit what a caller can place.
  panel.PlaceInk({.left = 0, .top = 0, .width = 552, .height = 768});
  ASSERT_FALSE(panel.Glyphs().empty());
  EXPECT_EQ(panel.Glyphs().front().x, 0);
  EXPECT_EQ(panel.Glyphs().front().y, 0);
}

TEST(GlyphPanel, KeepsAGlyphWithAnyPartOnThePageAndNoneThatIsWhollyOffIt) {
  Fixture fixture;
  GlyphPanel& panel = fixture.panel;
  const std::int32_t width = panel.PageWidth();
  const std::int32_t height = panel.PageHeight();
  ASSERT_EQ(width, 64);
  ASSERT_EQ(height, 48);
  // Completely past each edge.
  panel.Place(fixture.letter, width, 20);
  panel.Place(fixture.letter, -8, 20);
  panel.Place(fixture.letter, 5, height + 10);
  panel.Place(fixture.letter, 5, 0);
  EXPECT_TRUE(panel.Glyphs().empty());
  // With one column or one row on the page.
  panel.Place(fixture.letter, width - 1, 20);
  panel.Place(fixture.letter, -7, 20);
  panel.Place(fixture.letter, 5, height + 9);
  panel.Place(fixture.letter, 5, 1);
  ASSERT_EQ(panel.Glyphs().size(), 4U);
  EXPECT_EQ(panel.Glyphs()[0].x, width - 1);
  EXPECT_EQ(panel.Glyphs()[1].x, -7);
  EXPECT_EQ(panel.Glyphs()[2].y, height - 1);
  EXPECT_EQ(panel.Glyphs()[3].y, -9);
  panel.Show(GlyphPanel::Change::kAnew);
  EXPECT_EQ(fixture.Finish(), Turn::kShown);
  EXPECT_EQ(fixture.display.LevelAt(63, 10), 0);
  EXPECT_EQ(fixture.display.LevelAt(0, 10), 0);
  EXPECT_EQ(fixture.display.LevelAt(1, 10), 3);
  EXPECT_EQ(fixture.display.LevelAt(5, 47), 0);
  EXPECT_EQ(fixture.display.LevelAt(5, 0), 0);
  EXPECT_EQ(fixture.display.LevelAt(5, 1), 3);
}

TEST(GlyphPanel, CountsTheGlyphsItHasNoRoomForAndStartsOverWhenCleared) {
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

TEST(GlyphPanel, WritesNoMoreOfAnAbandonedPageAndShowsItAgainFromTheList) {
  Fixture fixture;
  GlyphPanel& panel = fixture.panel;
  panel.Place(fixture.letter, 5, 20);
  panel.Show(GlyphPanel::Change::kAnew);
  EXPECT_EQ(fixture.OneBand(), Turn::kWorking);
  EXPECT_TRUE(panel.Writing());
  const std::size_t written = fixture.display.Count(Op::kWrite);
  EXPECT_EQ(written, 1U);  // A band, in the new-image plane.

  panel.GiveUp();
  EXPECT_FALSE(panel.Writing());
  EXPECT_FALSE(panel.WorkWaiting());
  EXPECT_EQ(fixture.OneBand(), Turn::kIdle);
  EXPECT_EQ(fixture.display.Count(Op::kWrite), written);
  EXPECT_EQ(fixture.display.Count(Op::kRefresh), 0U);
  EXPECT_EQ(panel.Glyphs().size(), 1U);

  // The panel writes the page again from its first row.
  panel.Show(GlyphPanel::Change::kAnew);
  EXPECT_EQ(fixture.OneBand(), Turn::kWorking);
  ASSERT_EQ(fixture.display.calls.size(), 3U);  // The start, and two writes.
  EXPECT_EQ(fixture.display.calls[2].firstRow, 0);
  EXPECT_EQ(fixture.Finish(), Turn::kShown);
  EXPECT_EQ(fixture.display.Count(Op::kRefresh), 1U);
  EXPECT_EQ(fixture.display.LevelAt(5, 10), 0);
  EXPECT_EQ(fixture.display.LevelAt(4, 10), 3);
}

TEST(GlyphPanel, TimesEachPageSeparately) {
  Fixture fixture;
  GlyphPanel& panel = fixture.panel;
  panel.Place(fixture.letter, 5, 20);
  panel.Show(GlyphPanel::Change::kAnew);
  ASSERT_EQ(fixture.Finish(), Turn::kShown);
  const std::uint64_t planes = panel.PlanesUs();
  const std::uint64_t refresh = panel.RefreshUs();
  EXPECT_GT(planes, 0U);
  EXPECT_GT(refresh, 0U);
  // SteppingClock gives the same page the same time again.
  panel.Show(GlyphPanel::Change::kAnew);
  ASSERT_EQ(fixture.Finish(), Turn::kShown);
  EXPECT_EQ(panel.PlanesUs(), planes);
  EXPECT_EQ(panel.RefreshUs(), refresh);
}

TEST(GlyphPanel, TellsWhenThePageLastShownAppearedAndNotWhenTheOneBeforeItDid) {
  Fixture fixture;
  GlyphPanel& panel = fixture.panel;
  EXPECT_EQ(panel.ShownAtUs(), 0U);
  fixture.ShowAt(5, fixture.gray, Change::kAnew);
  EXPECT_EQ(panel.ShownAtUs(), 0U);
  ASSERT_EQ(fixture.Finish(), Turn::kShown);
  const std::uint64_t first = panel.ShownAtUs();
  EXPECT_GT(first, 0U);
  EXPECT_LT(first, fixture.clock.NowUs());
  // Until the refresh of the next page begins, the panel still shows the first.
  fixture.ShowAt(20, fixture.gray, Change::kTurn);
  const std::size_t before = fixture.display.Count(Op::kRefresh);
  while (fixture.display.Count(Op::kRefresh) == before) {
    EXPECT_EQ(panel.ShownAtUs(), 0U);
    ASSERT_NE(fixture.OneBand(), Turn::kFailed);
  }
  EXPECT_EQ(panel.ShownAtUs(), 0U) << "the refresh has only begun";
  ASSERT_EQ(fixture.Finish(), Turn::kShown);
  EXPECT_GT(panel.ShownAtUs(), first);
}

TEST(GlyphPanel, DrawsABitmapTheWayItDrawsAGlyph) {
  Fixture fixture;
  GlyphPanel& panel = fixture.panel;
  // A bitmap of 4 by 2 pixels, one byte into the memory. Its first row is
  // black, and its second row is black only at both ends.
  const std::array<std::uint8_t, 3> bitmaps{0x55, 0xFF, 0xC3};
  panel.UseBitmaps(bitmaps);
  panel.PlaceBitmap(1, 4, 2, 10, 20);
  // The panel does not draw a bitmap that runs past the end of the memory.
  panel.PlaceBitmap(2, 4, 2, 30, 20);
  // The panel ignores a bitmap that is empty or off the page.
  panel.PlaceBitmap(1, 0, 2, 40, 20);
  panel.PlaceBitmap(1, 4, 2, panel.PageWidth(), 20);
  ASSERT_EQ(panel.Glyphs().size(), 2U);
  EXPECT_EQ(panel.Glyphs()[0].kind, GlyphPanel::Placed::Kind::kBitmap);
  EXPECT_EQ(panel.Glyphs()[0].x, 10);
  EXPECT_EQ(panel.Glyphs()[0].y, 20);
  EXPECT_EQ(panel.Glyphs()[0].width, 4);
  EXPECT_EQ(panel.Glyphs()[0].height, 2);
  panel.Place(fixture.letter, 50, 30);
  EXPECT_EQ(panel.Glyphs()[2].kind, GlyphPanel::Placed::Kind::kGlyph);
  panel.Show(GlyphPanel::Change::kAnew);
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

TEST(GlyphPanel, ShowsATurnedPageWithAFastRefreshAfterWritingOnlyTheNewImagePlane) {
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
  EXPECT_EQ(fixture.display.LevelAt(5, 12), 3);
  EXPECT_EQ(fixture.display.LevelAt(30, 12), 0);
}

TEST(GlyphPanel, WritesAPageAheadSoThatATurnToItStartsTheRefreshAtOnce) {
  Fixture fixture;
  GlyphPanel& panel = fixture.panel;
  fixture.ShowAt(5, fixture.letter, Change::kAnew);
  ASSERT_EQ(fixture.Finish(), Turn::kShown);

  panel.Clear();
  panel.Place(fixture.letter, 30, 20);
  const std::size_t ahead = fixture.display.calls.size();
  ASSERT_TRUE(panel.Prepare());
  EXPECT_TRUE(panel.Prepared());
  EXPECT_EQ(fixture.Finish(), Turn::kIdle);
  // The panel wrote the new-image plane, and still shows the first page.
  EXPECT_EQ(fixture.WrittenBefore(DisplayPlane::kNew, ahead), 3U);
  EXPECT_EQ(fixture.display.Count(Op::kRefresh), 1U);
  EXPECT_EQ(fixture.display.LevelAt(5, 12), 0);
  EXPECT_EQ(fixture.display.LevelAt(30, 12), 3);

  const std::size_t shown = fixture.display.calls.size();
  panel.Show(Change::kTurn);
  ASSERT_EQ(fixture.Finish(), Turn::kShown);
  EXPECT_FALSE(panel.Prepared());
  // The panel starts the refresh without writing anything first.
  ASSERT_LT(shown, fixture.display.calls.size());
  EXPECT_EQ(fixture.display.calls[shown].op, Op::kRefresh);
  EXPECT_EQ(panel.Mode(), RefreshMode::kFast);
  EXPECT_EQ(fixture.display.LevelAt(5, 12), 3);
  EXPECT_EQ(fixture.display.LevelAt(30, 12), 0);
}

TEST(GlyphPanel, WritesAPageThatChangedAfterItWasWrittenAheadLikeAnyOtherPage) {
  Fixture fixture;
  GlyphPanel& panel = fixture.panel;
  fixture.ShowAt(5, fixture.letter, Change::kAnew);
  ASSERT_EQ(fixture.Finish(), Turn::kShown);
  panel.Clear();
  panel.Place(fixture.letter, 30, 20);
  ASSERT_TRUE(panel.Prepare());
  ASSERT_EQ(fixture.Finish(), Turn::kIdle);

  // The reader turns back, so the list holds a page that the panel did not
  // write ahead.
  panel.Clear();
  panel.Place(fixture.letter, 45, 20);
  EXPECT_FALSE(panel.Prepared());
  const std::size_t shown = fixture.display.calls.size();
  panel.Show(Change::kTurn);
  ASSERT_EQ(fixture.Finish(), Turn::kShown);
  EXPECT_EQ(fixture.WrittenBefore(DisplayPlane::kNew, shown), 3U);
  EXPECT_EQ(fixture.display.LevelAt(45, 12), 0);
  EXPECT_EQ(fixture.display.LevelAt(30, 12), 3);
  EXPECT_EQ(fixture.display.LevelAt(5, 12), 3);
}

TEST(GlyphPanel, StopsWritingAPageAheadOnceTheListChanges) {
  Fixture fixture;
  GlyphPanel& panel = fixture.panel;
  fixture.ShowAt(5, fixture.letter, Change::kAnew);
  ASSERT_EQ(fixture.Finish(), Turn::kShown);
  panel.Clear();
  panel.Place(fixture.letter, 30, 20);
  const std::size_t ahead = fixture.display.calls.size();
  ASSERT_TRUE(panel.Prepare());
  fixture.OneBand();
  ASSERT_TRUE(panel.WritingAhead());
  ASSERT_EQ(fixture.WrittenBefore(DisplayPlane::kNew, ahead), 1U);

  // The list changes after the panel has written one band of three. The panel
  // stops writing, and accepts the new page immediately.
  panel.Clear();
  EXPECT_FALSE(panel.WritingAhead());
  EXPECT_FALSE(fixture.planes.Busy());
  panel.Place(fixture.letter, 45, 20);
  panel.Show(Change::kTurn);
  ASSERT_EQ(fixture.Finish(), Turn::kShown);
  EXPECT_EQ(fixture.WrittenBefore(DisplayPlane::kNew, ahead), 4U);
  EXPECT_EQ(panel.Mode(), RefreshMode::kFast);
  EXPECT_EQ(fixture.display.LevelAt(45, 12), 0);
  EXPECT_EQ(fixture.display.LevelAt(30, 12), 3);
  EXPECT_EQ(fixture.display.LevelAt(5, 12), 3);
}

TEST(GlyphPanel, FreesItsMemoryOnceAPagesRefreshHasBegunAndAllocatesItAgainToShowAnother) {
  Fixture fixture;
  GlyphPanel& panel = fixture.panel;
  fixture.ShowAt(5, fixture.letter, Change::kAnew);
  for (int band = 0; band < 100 && panel.Writing(); ++band) {
    fixture.OneBand();
  }
  ASSERT_FALSE(panel.Writing());
  ASSERT_EQ(fixture.display.Count(Op::kRefresh), 1U);
  panel.GiveBackMemory();
  EXPECT_TRUE(panel.Glyphs().empty());
  EXPECT_FALSE(fixture.planes.Holding());
  // The refresh finishes without the list.
  for (int turn = 0; turn < 100 && fixture.planes.Busy(); ++turn) {
    fixture.display.busy = false;
    fixture.planes.Tick(fixture.clock.NowUs() + 1000);
  }
  EXPECT_FALSE(fixture.planes.Busy());
  EXPECT_EQ(fixture.display.LevelAt(5, 12), 0);
  ASSERT_TRUE(panel.TakeMemoryBack());
  fixture.ShowAt(30, fixture.letter, Change::kTurn);
  ASSERT_EQ(fixture.Finish(), Turn::kShown);
  EXPECT_EQ(fixture.display.LevelAt(30, 12), 0);
  EXPECT_EQ(fixture.display.LevelAt(5, 12), 3);
}

TEST(GlyphPanel, WritesAPageOnceWhenItIsRequestedBeforeAnyOfItIsWrittenAhead) {
  Fixture fixture;
  GlyphPanel& panel = fixture.panel;
  fixture.ShowAt(5, fixture.letter, Change::kAnew);
  ASSERT_EQ(fixture.Finish(), Turn::kShown);
  panel.Clear();
  panel.Place(fixture.letter, 30, 20);
  const std::size_t ahead = fixture.display.calls.size();
  ASSERT_TRUE(panel.Prepare());
  panel.Show(Change::kTurn);
  ASSERT_EQ(fixture.Finish(), Turn::kShown);
  EXPECT_EQ(fixture.WrittenBefore(DisplayPlane::kNew, ahead), 3U);
  EXPECT_EQ(panel.Mode(), RefreshMode::kFast);
  EXPECT_EQ(fixture.display.LevelAt(30, 12), 0);
}

TEST(GlyphPanel, WritesAPageOnceWhenItIsRequestedPartWayThroughWritingItAhead) {
  // The time that the panel takes to write a page that it did not write ahead.
  std::uint64_t wholeUs = 0;
  {
    Fixture fixture;
    fixture.ShowAt(5, fixture.letter, Change::kAnew);
    ASSERT_EQ(fixture.Finish(), Turn::kShown);
    fixture.ShowAt(30, fixture.letter, Change::kTurn);
    ASSERT_EQ(fixture.Finish(), Turn::kShown);
    wholeUs = fixture.panel.PlanesUs();
  }
  // The request comes after one band, after two, and after all three but before
  // the glyph panel has seen the writing end. The panel writes only the bands
  // that are left, and PlanesUs() covers only those.
  for (std::size_t written = 1; written <= 3; ++written) {
    Fixture fixture;
    GlyphPanel& panel = fixture.panel;
    fixture.ShowAt(5, fixture.letter, Change::kAnew);
    ASSERT_EQ(fixture.Finish(), Turn::kShown);
    panel.Clear();
    panel.Place(fixture.letter, 30, 20);
    const std::size_t ahead = fixture.display.calls.size();
    ASSERT_TRUE(panel.Prepare());
    for (std::size_t band = 0; band < written && band < 2; ++band) {
      fixture.OneBand();
    }
    if (written == 3) {
      fixture.planes.Tick(fixture.clock.NowUs());
      ASSERT_FALSE(fixture.planes.Busy());
    }
    ASSERT_TRUE(panel.WritingAhead());
    ASSERT_EQ(fixture.WrittenBefore(DisplayPlane::kNew, ahead), written);
    const std::size_t asked = fixture.display.calls.size();
    panel.Show(Change::kTurn);
    ASSERT_EQ(fixture.Finish(), Turn::kShown);
    EXPECT_EQ(fixture.WrittenBefore(DisplayPlane::kNew, ahead), 3U) << written << " bands ahead";
    EXPECT_EQ(fixture.WrittenBefore(DisplayPlane::kOld, ahead), 0U) << written << " bands ahead";
    EXPECT_EQ(panel.Mode(), RefreshMode::kFast) << written << " bands ahead";
    EXPECT_FALSE(panel.Prepared());
    EXPECT_LT(panel.PlanesUs(), wholeUs) << written << " bands ahead";
    if (written < 3) {
      EXPECT_GT(panel.PlanesUs(), 0U) << written << " bands ahead";
    } else {
      ASSERT_LT(asked, fixture.display.calls.size());
      EXPECT_EQ(fixture.display.calls[asked].op, Op::kRefresh);
    }
    EXPECT_EQ(fixture.display.LevelAt(30, 12), 0) << written << " bands ahead";
    EXPECT_EQ(fixture.display.LevelAt(5, 12), 3) << written << " bands ahead";
  }
}

TEST(GlyphPanel, WritesAPageOnceWhenItIsRequestedAnewPartWayThroughWritingItAhead) {
  // A half refresh needs only the new-image plane, so the panel can continue
  // the writing for it too.
  Fixture fixture;
  GlyphPanel& panel = fixture.panel;
  fixture.ShowAt(5, fixture.letter, Change::kAnew);
  ASSERT_EQ(fixture.Finish(), Turn::kShown);
  panel.Clear();
  panel.Place(fixture.letter, 30, 20);
  const std::size_t ahead = fixture.display.calls.size();
  ASSERT_TRUE(panel.Prepare());
  fixture.OneBand();
  ASSERT_TRUE(panel.WritingAhead());
  ASSERT_EQ(fixture.WrittenBefore(DisplayPlane::kNew, ahead), 1U);
  panel.Show(Change::kAnew);
  ASSERT_EQ(fixture.Finish(), Turn::kShown);
  EXPECT_EQ(fixture.WrittenBefore(DisplayPlane::kNew, ahead), 3U);
  EXPECT_EQ(fixture.WrittenBefore(DisplayPlane::kOld, ahead), 0U);
  EXPECT_EQ(panel.Mode(), RefreshMode::kHalf);
  EXPECT_EQ(fixture.display.LevelAt(30, 12), 0);
  EXPECT_EQ(fixture.display.LevelAt(5, 12), 3);
}

TEST(GlyphPanel, DoesNotWriteAPageAheadIfItIsTheFirstOrWhileAPageIsShown) {
  Fixture fixture;
  GlyphPanel& panel = fixture.panel;
  panel.Place(fixture.letter, 5, 20);
  EXPECT_FALSE(panel.Prepare());
  panel.Show(Change::kAnew);
  EXPECT_FALSE(panel.Prepare());
  ASSERT_EQ(fixture.Finish(), Turn::kShown);
  EXPECT_TRUE(panel.Prepare());
}

TEST(GlyphPanel, WritesEveryPageOfTheCadenceAheadTheOneWithAHalfRefreshIncluded) {
  Fixture fixture;
  GlyphPanel& panel = fixture.panel;
  fixture.ShowAt(5, fixture.gray, Change::kAnew);
  ASSERT_EQ(fixture.Finish(), Turn::kShown);
  for (std::uint32_t page = 1; page <= GlyphPanel::kHalfEvery + 1; ++page) {
    const std::int32_t left = page % 2 == 0 ? 5 : 30;
    const std::int32_t before = 35 - left;
    panel.Clear();
    panel.Place(fixture.gray, left, 20);
    ASSERT_TRUE(panel.Prepare()) << page;
    ASSERT_EQ(fixture.Finish(), Turn::kIdle) << page;
    // The panel starts the refresh without writing anything first.
    const std::size_t asked = fixture.display.calls.size();
    panel.Show(Change::kTurn);
    ASSERT_LT(asked, fixture.display.calls.size()) << page;
    EXPECT_EQ(fixture.display.calls[asked].op, Op::kRefresh) << page;
    ASSERT_EQ(fixture.Finish(), Turn::kShown) << page;
    EXPECT_EQ(panel.Mode(), page == GlyphPanel::kHalfEvery ? RefreshMode::kHalf : RefreshMode::kFast) << page;
    EXPECT_EQ(fixture.display.LevelAt(static_cast<std::size_t>(left), 12), 2) << page;
    EXPECT_EQ(fixture.display.LevelAt(static_cast<std::size_t>(before), 12), 3) << page;
  }
}

TEST(GlyphPanel, ShowsAPageAnewWithAHalfRefreshAfterWritingOnlyTheNewImagePlane) {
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
  EXPECT_EQ(fixture.WrittenBefore(DisplayPlane::kOld, from), 0U);
  EXPECT_EQ(fixture.display.LevelAt(5, 12), 3);
  EXPECT_EQ(fixture.display.LevelAt(30, 12), 0);
}

TEST(GlyphPanel, ShowsTheFirstPageWithAFullRefreshAndEveryFifteenthTurnedPageWithAHalfOne) {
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

TEST(GlyphPanel, ShowsTheFirstPageWithAHalfRefreshWhereItsOwnerAsksForIt) {
  for (const Change change : {Change::kTurn, Change::kMore, Change::kAnew}) {
    Fixture fixture;
    GlyphPanel& panel = fixture.panel;
    panel.StartWithHalfRefresh();
    fixture.ShowAt(5, fixture.letter, change);
    ASSERT_EQ(fixture.Finish(), Turn::kShown);
    EXPECT_EQ(panel.Mode(), RefreshMode::kHalf);
    // The panel counts the next pages from this half refresh.
    for (std::uint32_t page = 1; page <= GlyphPanel::kHalfEvery; ++page) {
      fixture.ShowAt(page % 2 == 0 ? 5 : 30, fixture.letter, Change::kTurn);
      ASSERT_EQ(fixture.Finish(), Turn::kShown);
      EXPECT_EQ(panel.Mode(), page == GlyphPanel::kHalfEvery ? RefreshMode::kHalf : RefreshMode::kFast) << page;
    }
    // A panel that has failed may show part of a page.
    ASSERT_TRUE(panel.StartAgain());
    fixture.ShowAt(5, fixture.letter, Change::kTurn);
    ASSERT_EQ(fixture.Finish(), Turn::kShown);
    EXPECT_EQ(panel.Mode(), RefreshMode::kFull);
  }
}

TEST(GlyphPanel, ShowsMoreOnAPageWithAFastRefreshAndCountsOnlyThePagesTurned) {
  Fixture fixture;
  GlyphPanel& panel = fixture.panel;
  fixture.ShowAt(5, fixture.letter, Change::kMore);
  ASSERT_EQ(fixture.Finish(), Turn::kShown);
  EXPECT_EQ(panel.Mode(), RefreshMode::kFull);
  // The test shows each page twice more with something added.
  for (std::uint32_t page = 1; page <= 2 * GlyphPanel::kHalfEvery; ++page) {
    fixture.ShowAt(page % 2 == 0 ? 5 : 30, fixture.letter, Change::kTurn);
    ASSERT_EQ(fixture.Finish(), Turn::kShown);
    EXPECT_EQ(panel.Mode(), page % GlyphPanel::kHalfEvery == 0 ? RefreshMode::kHalf : RefreshMode::kFast) << page;
    for (const std::int32_t more : {12, 20}) {
      panel.Place(fixture.letter, more, 20);
      panel.Show(Change::kMore);
      ASSERT_EQ(fixture.Finish(), Turn::kShown);
      EXPECT_EQ(panel.Mode(), RefreshMode::kFast) << page;
    }
  }
}

TEST(GlyphPanel, CountsFromAHalfRefreshThatShowingMoreNeeded) {
  Fixture fixture;
  GlyphPanel& panel = fixture.panel;
  fixture.ShowAt(5, fixture.letter, Change::kTurn);
  ASSERT_EQ(fixture.Finish(), Turn::kShown);
  for (int page = 0; page < 3; ++page) {
    fixture.ShowAt(page % 2 == 0 ? 30 : 5, fixture.gray, Change::kTurn);
    ASSERT_EQ(fixture.Finish(), Turn::kShown);
    ASSERT_EQ(panel.Mode(), RefreshMode::kFast);
  }
  // The list changes before the panel has written the old-image plane again, so
  // a fast refresh would not be correct.
  fixture.ShowAt(5, fixture.gray, Change::kTurn);
  const std::size_t grays = fixture.display.Count(Op::kGrayRefresh);
  for (int turn = 0; turn < 1000 && fixture.display.Count(Op::kGrayRefresh) == grays; ++turn) {
    fixture.display.busy = false;
    static_cast<void>(fixture.OneBand());
  }
  fixture.display.busy = false;
  ASSERT_EQ(fixture.OneBand(), Turn::kWorking);
  panel.Place(fixture.letter, 30, 20);
  panel.Show(Change::kMore);
  ASSERT_EQ(fixture.Finish(), Turn::kShown);
  ASSERT_EQ(panel.Mode(), RefreshMode::kHalf);
  for (std::uint32_t page = 1; page <= GlyphPanel::kHalfEvery; ++page) {
    fixture.ShowAt(page % 2 == 0 ? 5 : 30, fixture.letter, Change::kTurn);
    ASSERT_EQ(fixture.Finish(), Turn::kShown);
    EXPECT_EQ(panel.Mode(), page == GlyphPanel::kHalfEvery ? RefreshMode::kHalf : RefreshMode::kFast) << page;
  }
}

TEST(GlyphPanel, StartsAgainAfterThePanelFailsKeepsTheListAndShowsTheNextPageWithAFullRefresh) {
  Fixture fixture;
  GlyphPanel& panel = fixture.panel;
  fixture.ShowAt(5, fixture.letter, Change::kTurn);
  ASSERT_EQ(fixture.Finish(), Turn::kShown);
  fixture.display.failWrites = true;
  fixture.ShowAt(30, fixture.letter, Change::kTurn);
  ASSERT_EQ(panel.Glyphs().size(), 1U);
  const std::int16_t x = panel.Glyphs()[0].x;
  EXPECT_EQ(fixture.Finish(), Turn::kFailed);
  EXPECT_TRUE(panel.Failed());
  EXPECT_EQ(fixture.display.Count(Op::kStop), 1U);
  // The panel fails to start.
  fixture.display.failWrites = false;
  fixture.display.present = false;
  EXPECT_FALSE(panel.StartAgain());
  EXPECT_TRUE(panel.Failed());
  EXPECT_EQ(fixture.Finish(), Turn::kFailed);
  fixture.display.present = true;
  ASSERT_TRUE(panel.StartAgain());
  EXPECT_FALSE(panel.Failed());
  EXPECT_TRUE(panel.Idle());
  ASSERT_EQ(panel.Glyphs().size(), 1U);
  EXPECT_EQ(panel.Glyphs()[0].x, x);
  panel.Show(Change::kTurn);
  ASSERT_EQ(fixture.Finish(), Turn::kShown);
  EXPECT_EQ(panel.Mode(), RefreshMode::kFull);
  fixture.ShowAt(5, fixture.letter, Change::kTurn);
  ASSERT_EQ(fixture.Finish(), Turn::kShown);
  EXPECT_EQ(panel.Mode(), RefreshMode::kFast);
}

TEST(GlyphPanel, LeavesNoGrayFromThePreviousPageWhenAFastRefreshTurnsThePage) {
  Fixture fixture;
  GlyphPanel& panel = fixture.panel;
  fixture.ShowAt(5, fixture.gray, Change::kAnew);
  ASSERT_EQ(fixture.Finish(), Turn::kShown);
  ASSERT_TRUE(panel.GrayShown());
  EXPECT_EQ(fixture.display.LevelAt(5, 12), 2);
  // The gray pass changes both planes, so the panel writes the page into the
  // old-image plane again.
  EXPECT_TRUE(panel.OldPlaneWritten());

  // Gray to white, and white to gray.
  fixture.ShowAt(30, fixture.gray, Change::kTurn);
  ASSERT_EQ(fixture.Finish(), Turn::kShown);
  EXPECT_EQ(panel.Mode(), RefreshMode::kFast);
  EXPECT_EQ(fixture.display.LevelAt(5, 12), 3);
  EXPECT_EQ(fixture.display.LevelAt(30, 12), 2);
  // Gray to black.
  fixture.ShowAt(30, fixture.letter, Change::kTurn);
  ASSERT_EQ(fixture.Finish(), Turn::kShown);
  EXPECT_EQ(panel.Mode(), RefreshMode::kFast);
  EXPECT_EQ(fixture.display.LevelAt(30, 12), 0);
  EXPECT_EQ(fixture.display.LevelAt(5, 12), 3);
}

TEST(GlyphPanel, WritesTheOldImagePlaneAgainAfterTheVoltagesSwitchOffOnAPanelThatSwapsItsPlanes) {
  Fixture fixture;
  GlyphPanel& panel = fixture.panel;
  // Without grays, the drive voltages switch off at the end of each refresh.
  // The driver then treats the contents of this panel's planes as unknown, so
  // it writes the old-image plane again after every page, also after a full
  // refresh.
  fixture.ShowAt(5, fixture.letter, Change::kAnew);
  ASSERT_EQ(fixture.Finish(), Turn::kShown);
  EXPECT_TRUE(panel.OldPlaneWritten());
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

TEST(GlyphPanel, WritesTheOldImagePlaneAgainOnlyAfterTheGrayPassOnAPanelThatCopiesItsPlanes) {
  Fixture fixture;
  fixture.display.keeping = bn::hw::PlaneKeeping::kCopying;
  GlyphPanel& panel = fixture.panel;
  // On this panel, a refresh without grays leaves the page in both planes.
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
  // The gray pass changes both planes of this panel too.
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

TEST(GlyphPanel, ShowsAPageWithAHalfRefreshWhenTheOldImagePlaneWasNotWrittenAgain) {
  Fixture fixture;
  GlyphPanel& panel = fixture.panel;
  fixture.ShowAt(5, fixture.gray, Change::kAnew);
  // Runs the panel until the gray pass is over, but not yet the writing of the
  // old-image plane.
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

  const std::size_t from = fixture.display.calls.size();
  fixture.ShowAt(30, fixture.letter, Change::kTurn);
  ASSERT_EQ(fixture.Finish(), Turn::kShown);
  EXPECT_EQ(panel.Mode(), RefreshMode::kHalf);
  EXPECT_EQ(fixture.WrittenBefore(DisplayPlane::kNew, from), 3U);
  EXPECT_EQ(fixture.WrittenBefore(DisplayPlane::kOld, from), 0U);
  EXPECT_EQ(fixture.display.LevelAt(5, 12), 3);
  EXPECT_EQ(fixture.display.LevelAt(30, 12), 0);
}

TEST(GlyphPanel, WritesOnlyThePageShownIntoTheOldImagePlaneAgain) {
  // The test empties the list, or adds to it, before the panel has written the
  // page into the old-image plane again.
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
    EXPECT_EQ(fixture.OneBand(), Turn::kIdle) << emptied;
    EXPECT_FALSE(panel.WorkWaiting()) << emptied;
    EXPECT_EQ(fixture.display.Count(Op::kWrite), writes) << emptied;
    panel.Show(Change::kTurn);
    ASSERT_EQ(fixture.Finish(), Turn::kShown);
    EXPECT_EQ(panel.Mode(), RefreshMode::kHalf) << emptied;
  }
}

TEST(GlyphPanel, TurnsWithAFastRefreshAfterAPageWhoseGraysItSkipped) {
  Fixture fixture;
  GlyphPanel& panel = fixture.panel;
  fixture.ShowAt(5, fixture.gray, Change::kAnew);
  ASSERT_EQ(fixture.Finish(true), Turn::kShown);
  EXPECT_FALSE(panel.GrayShown());
  EXPECT_STREQ(panel.GrayNote(), "something else was requested");
  EXPECT_EQ(fixture.display.LevelAt(5, 12), 0);  // Left black.
  fixture.ShowAt(30, fixture.gray, Change::kTurn);
  ASSERT_EQ(fixture.Finish(true), Turn::kShown);
  EXPECT_EQ(panel.Mode(), RefreshMode::kFast);
  // This panel swaps its planes back when the voltages switch off.
  EXPECT_TRUE(panel.OldPlaneWritten());
  fixture.ShowAt(50, fixture.letter, Change::kTurn);
  ASSERT_EQ(fixture.Finish(), Turn::kShown);
  EXPECT_EQ(panel.Mode(), RefreshMode::kFast);
  EXPECT_EQ(fixture.display.LevelAt(5, 12), 3);
  EXPECT_EQ(fixture.display.LevelAt(30, 12), 3);
  EXPECT_EQ(fixture.display.LevelAt(50, 12), 0);
}

TEST(GlyphPanel, WritesTheOldImagePlaneOnlyAfterTheVoltagesAreOff) {
  Fixture fixture;
  GlyphPanel& panel = fixture.panel;
  fixture.ShowAt(5, fixture.gray, Change::kAnew);
  ASSERT_EQ(fixture.Finish(true), Turn::kShown);
  // The panel skips the grays, and is busy while the drive voltages switch off.
  fixture.ShowAt(30, fixture.gray, Change::kTurn);
  const std::size_t offs = fixture.display.Count(Op::kPowerOff);
  for (int turn = 0; turn < 1000 && fixture.display.Count(Op::kPowerOff) == offs; ++turn) {
    fixture.display.busy = false;
    const std::uint64_t now = fixture.clock.NowUs();
    static_cast<void>(panel.Tick(now + 1000, true));
  }
  ASSERT_EQ(fixture.display.Count(Op::kPowerOff), offs + 1);
  ASSERT_TRUE(fixture.display.busy);
  const std::size_t writes = fixture.display.Count(Op::kWrite);
  const std::uint64_t now = fixture.clock.NowUs();
  EXPECT_EQ(panel.Tick(now + 1000, true), Turn::kWaiting);
  EXPECT_EQ(fixture.display.Count(Op::kWrite), writes);
  EXPECT_EQ(fixture.display.refused, 0);
  ASSERT_EQ(fixture.Finish(true), Turn::kShown);
  EXPECT_TRUE(panel.OldPlaneWritten());
  EXPECT_EQ(fixture.display.Count(Op::kWrite), writes + 3);
}

TEST(GlyphPanel, TimesAPageFromTheButtonPressThatRequestedIt) {
  Fixture fixture;
  GlyphPanel& panel = fixture.panel;
  fixture.ShowAt(5, fixture.letter, Change::kAnew);
  ASSERT_EQ(fixture.Finish(), Turn::kShown);
  EXPECT_EQ(panel.PressToRefreshUs(), 0U);
  EXPECT_EQ(panel.PressToShownUs(), 0U);

  // The press is 5 ms before the call to Show().
  const std::uint64_t pressed = fixture.clock.NowUs();
  fixture.clock.now += 5000;
  fixture.ShowAt(30, fixture.letter, Change::kTurn, {.atUs = pressed, .button = bn::core::Button::kDown});
  ASSERT_EQ(fixture.Finish(), Turn::kShown);
  EXPECT_GT(panel.PressToRefreshUs(), 5000U);
  EXPECT_GT(panel.PressToShownUs(), panel.PressToRefreshUs());
}

// Supplies pictures whose ink is (x + y + index) % 4, and records each row that
// the panel requests.
class Pictures final : public bn::draw::PictureRows {
 public:
  struct Asked {
    std::uint32_t index;
    std::uint32_t y;
  };
  static std::uint8_t InkAt(std::uint32_t index, std::uint32_t x, std::uint32_t y) {
    return static_cast<std::uint8_t>((x + y + index) % 4);
  }
  bool Row(std::uint32_t index, std::uint32_t y, std::span<std::uint8_t> ink) noexcept override {
    asked.push_back({index, y});
    if (y == refused) {
      return false;
    }
    for (std::size_t x = 0; x < ink.size(); ++x) {
      ink[x] = InkAt(index, static_cast<std::uint32_t>(x), y);
    }
    return true;
  }
  std::vector<Asked> asked;
  std::uint32_t refused = 0xFFFFFFFF;
};

// Returns the level that a panel of four levels shows for `ink`.
std::uint8_t LevelFor(std::uint8_t ink) { return static_cast<std::uint8_t>(3 - ink); }

TEST(GlyphPanel, DrawsEachGlyphsInkAndTheDarkerInkWhereTwoOverlapWhicheverWayThePanelIsTurned) {
  for (const std::uint32_t levels : {4U, 2U}) {
    for (const bn::core::PanelTurn turn : {bn::core::PanelTurn::kNone, bn::core::PanelTurn::kHalf,
                                           bn::core::PanelTurn::kClockwise, bn::core::PanelTurn::kAnticlockwise}) {
      Fixture fixture(turn, levels);
      GlyphPanel& panel = fixture.panel;
      const std::size_t pageWidth = panel.PageWidth();
      const std::size_t pageHeight = panel.PageHeight();
      std::vector<std::uint8_t> ink(pageWidth * pageHeight, 0);
      // Two glyphs that overlap each other and the edge of a band.
      for (const auto& [pen, baseline] : {std::pair<std::size_t, std::size_t>{10, 20}, {13, 24}}) {
        panel.Place(fixture.mixed, static_cast<std::int32_t>(pen), static_cast<std::int32_t>(baseline));
        for (std::size_t y = 0; y < Fixture::kMixedHeight; ++y) {
          for (std::size_t x = 0; x < Fixture::kMixedWidth; ++x) {
            std::uint8_t& there = ink[((baseline - Fixture::kMixedHeight + y) * pageWidth) + pen + x];
            there = std::max(there, Fixture::MixedInk(x, y));
          }
        }
      }
      panel.Show(Change::kAnew);
      ASSERT_EQ(fixture.Finish(), Turn::kShown);
      EXPECT_EQ(panel.GrayShown(), levels == 4);
      for (std::size_t y = 0; y < pageHeight; ++y) {
        for (std::size_t x = 0; x < pageWidth; ++x) {
          const std::uint8_t wanted = ink[(y * pageWidth) + x];
          const auto [px, py] = OnPanel(turn, pageWidth, pageHeight, x, y);
          // On a panel of two levels, two or three levels of ink are black.
          ASSERT_EQ(fixture.display.LevelAt(px, py), levels == 4 ? LevelFor(wanted) : (wanted >= 2 ? 0 : 1))
              << levels << " levels, turn " << int{std::to_underlying(turn)} << " at " << x << "," << y;
        }
      }
    }
  }
}

TEST(GlyphPanel, DrawsAPicturesRowsWhereItWasPlacedWhicheverWayThePanelIsTurned) {
  for (const bn::core::PanelTurn turn : {bn::core::PanelTurn::kNone, bn::core::PanelTurn::kHalf,
                                         bn::core::PanelTurn::kClockwise, bn::core::PanelTurn::kAnticlockwise}) {
    Fixture fixture(turn);
    GlyphPanel& panel = fixture.panel;
    Pictures pictures;
    panel.UsePictureRows(&pictures);
    const std::size_t pageWidth = panel.PageWidth();
    const std::size_t pageHeight = panel.PageHeight();
    // The picture crosses the edges of a band and of a byte.
    ASSERT_TRUE(panel.PlacePicture(5, 3, 13, 11, 22));
    panel.Place(fixture.letter, 20, 12);
    panel.Show(Change::kAnew);
    ASSERT_EQ(fixture.Finish(), Turn::kShown) << int{std::to_underlying(turn)};
    EXPECT_TRUE(panel.GrayShown());
    for (std::size_t y = 0; y < pageHeight; ++y) {
      for (std::size_t x = 0; x < pageWidth; ++x) {
        std::uint8_t ink = 0;
        if (x >= 3 && x < 14 && y >= 13 && y < 35) {
          ink = Pictures::InkAt(5, static_cast<std::uint32_t>(x - 3), static_cast<std::uint32_t>(y - 13));
        } else if (x >= 20 && x < 28 && y >= 2 && y < 12) {
          ink = 3;  // The letter.
        }
        const auto [px, py] = OnPanel(turn, pageWidth, pageHeight, x, y);
        ASSERT_EQ(fixture.display.LevelAt(px, py), LevelFor(ink))
            << "turn " << int{std::to_underlying(turn)} << " at " << x << "," << y;
      }
    }
  }
}

TEST(GlyphPanel, FillsAndInvertsRectanglesWhereTheyWerePlacedWhicheverWayThePanelIsTurned) {
  for (const bn::core::PanelTurn turn : {bn::core::PanelTurn::kNone, bn::core::PanelTurn::kHalf,
                                         bn::core::PanelTurn::kClockwise, bn::core::PanelTurn::kAnticlockwise}) {
    Fixture fixture(turn);
    GlyphPanel& panel = fixture.panel;
    // The rectangles cross the edges of bands and bytes. The second overlaps
    // the first, and the third is partly off the page.
    panel.PlaceInk({.left = 3, .top = 5, .width = 17, .height = 20}, 2);
    panel.PlaceInk({.left = 10, .top = 15, .width = 21, .height = 4}, 1);
    panel.PlaceInk({.left = -4, .top = 30, .width = 9, .height = 3});
    // This one overlaps the first two rectangles and paper.
    panel.Invert({.left = 15, .top = 10, .width = 12, .height = 25});
    panel.Show(Change::kAnew);
    ASSERT_EQ(fixture.Finish(), Turn::kShown) << int{std::to_underlying(turn)};
    const auto in = [](std::size_t at, std::size_t from, std::size_t length) {
      return at >= from && at < from + length;
    };
    for (std::size_t y = 0; y < panel.PageHeight(); ++y) {
      for (std::size_t x = 0; x < panel.PageWidth(); ++x) {
        std::uint8_t ink = 0;
        if (in(x, 3, 17) && in(y, 5, 20)) {
          ink = 2;
        } else if (in(x, 10, 21) && in(y, 15, 4)) {
          ink = 1;
        } else if (in(x, 0, 5) && in(y, 30, 3)) {
          ink = 3;
        }
        if (in(x, 15, 12) && in(y, 10, 25)) {
          ink = static_cast<std::uint8_t>(3 - ink);
        }
        const auto [px, py] = OnPanel(turn, panel.PageWidth(), panel.PageHeight(), x, y);
        ASSERT_EQ(fixture.display.LevelAt(px, py), LevelFor(ink))
            << "turn " << int{std::to_underlying(turn)} << " at " << x << "," << y;
      }
    }
  }
}

TEST(GlyphPanel, InvertsWhatWasPlacedBeforeARectangleAndNotWhatIsPlacedAfterItOrAPicture) {
  Fixture fixture;
  GlyphPanel& panel = fixture.panel;
  Pictures pictures;
  panel.UsePictureRows(&pictures);
  // The inverted rectangle turns the black letter, at 4,10 to 12,20, into
  // paper, and the light gray glyph beside it into dark gray.
  panel.Place(fixture.letter, 4, 20);
  panel.Place(fixture.gray, 14, 20);
  ASSERT_TRUE(panel.PlacePicture(3, 40, 8, 4, 4));
  panel.Invert({.left = 0, .top = 8, .width = 48, .height = 14});
  panel.PlaceInk({.left = 4, .top = 10, .width = 2, .height = 2}, 1);
  panel.Show(Change::kAnew);
  ASSERT_EQ(fixture.Finish(), Turn::kShown);
  EXPECT_EQ(fixture.display.LevelAt(8, 15), LevelFor(0));
  EXPECT_EQ(fixture.display.LevelAt(16, 15), LevelFor(2));
  EXPECT_EQ(fixture.display.LevelAt(30, 15), LevelFor(3));
  EXPECT_EQ(fixture.display.LevelAt(4, 10), LevelFor(1));
  EXPECT_EQ(fixture.display.LevelAt(8, 7), LevelFor(0));
  EXPECT_EQ(fixture.display.LevelAt(50, 15), LevelFor(0));
  // The picture does not lighten the inverted rectangle, which is black there.
  EXPECT_EQ(fixture.display.LevelAt(40, 8), LevelFor(3));
  // A second inversion restores the page.
  panel.Clear();
  panel.Place(fixture.letter, 4, 20);
  panel.Invert({.left = 0, .top = 8, .width = 48, .height = 14});
  panel.Invert({.left = 0, .top = 8, .width = 48, .height = 14});
  panel.Show(Change::kAnew);
  ASSERT_EQ(fixture.Finish(), Turn::kShown);
  EXPECT_EQ(fixture.display.LevelAt(8, 15), LevelFor(3));
  EXPECT_EQ(fixture.display.LevelAt(30, 15), LevelFor(0));
}

TEST(GlyphPanel, KeepsARectangleLargerThanAPieceInPiecesThatDoNotOverlap) {
  Fixture fixture;
  fixture.display.Resize({.width = 600, .height = 300});
  GlyphPanel panel(fixture.planes, fixture.clock, fixture.fonts);
  ASSERT_TRUE(panel.Start());
  // The rectangle extends past every edge of the page.
  panel.Invert({.left = -20, .top = -20, .width = 700, .height = 400});
  ASSERT_EQ(panel.Glyphs().size(), 6U);
  std::size_t pixels = 0;
  for (const GlyphPanel::Placed& piece : panel.Glyphs()) {
    EXPECT_EQ(piece.kind, GlyphPanel::Placed::Kind::kInvert);
    EXPECT_LE(piece.x + piece.width, 600);
    EXPECT_LE(piece.y + piece.height, 300);
    pixels += std::size_t{piece.width} * piece.height;
  }
  EXPECT_EQ(pixels, 600U * 300U);
  // If two pieces overlapped, the overlap would be paper.
  panel.Show(Change::kAnew);
  for (int turn = 0; turn < 1000 && !panel.Idle(); ++turn) {
    fixture.display.busy = false;
    static_cast<void>(panel.Tick(fixture.clock.NowUs() + 1000, false));
  }
  ASSERT_TRUE(panel.Idle());
  for (std::size_t y = 0; y < 300; ++y) {
    for (std::size_t x = 0; x < 600; ++x) {
      ASSERT_EQ(fixture.display.LevelAt(x, y), LevelFor(3)) << x << "," << y;
    }
  }
}

TEST(GlyphPanel, KeepsNoRectangleWithNothingToDraw) {
  Fixture fixture;
  GlyphPanel& panel = fixture.panel;
  panel.PlaceInk({.left = 5, .top = 5, .width = 0, .height = 4});
  panel.PlaceInk({.left = 5, .top = 5, .width = 4, .height = -1});
  panel.PlaceInk({.left = 5, .top = 5, .width = 4, .height = 4}, 0);
  panel.PlaceInk({.left = 64, .top = 5, .width = 4, .height = 4});
  panel.Invert({.left = 5, .top = -4, .width = 4, .height = 4});
  EXPECT_TRUE(panel.Glyphs().empty());
  // PlaceInk() treats a level above kBlack as black.
  panel.PlaceInk({.left = 5, .top = 5, .width = 4, .height = 4}, 9);
  ASSERT_EQ(panel.Glyphs().size(), 1U);
  EXPECT_EQ(panel.Glyphs()[0].ink, GlyphPanel::kBlack);
}

TEST(GlyphPanel, RequestsAPicturesRowsInTheOrderOfThePagesRowsEachOncePerPass) {
  for (const bn::core::PanelTurn turn : {bn::core::PanelTurn::kNone, bn::core::PanelTurn::kHalf,
                                         bn::core::PanelTurn::kClockwise, bn::core::PanelTurn::kAnticlockwise}) {
    Fixture fixture(turn);
    GlyphPanel& panel = fixture.panel;
    Pictures pictures;
    panel.UsePictureRows(&pictures);
    // The second picture begins in the band in which the first ends.
    ASSERT_TRUE(panel.PlacePicture(0, 2, 3, 30, 10));
    ASSERT_TRUE(panel.PlacePicture(1, 2, 13, 30, 7));
    panel.Show(Change::kAnew);
    ASSERT_EQ(fixture.Finish(), Turn::kShown);
    // The panel requests the bands for black and white, for the grays, and for
    // the old-image plane.
    std::vector<std::pair<std::uint32_t, std::uint32_t>> expected;
    expected.reserve(51);  // Three passes of 10 rows and 7.
    for (int pass = 0; pass < 3; ++pass) {
      for (std::uint32_t y = 0; y < 10; ++y) {
        expected.emplace_back(0, y);
      }
      for (std::uint32_t y = 0; y < 7; ++y) {
        expected.emplace_back(1, y);
      }
    }
    std::vector<std::pair<std::uint32_t, std::uint32_t>> asked;
    asked.reserve(pictures.asked.size());
    for (const Pictures::Asked& a : pictures.asked) {
      asked.emplace_back(a.index, a.y);
    }
    EXPECT_EQ(asked, expected) << "turn " << int{std::to_underlying(turn)};
  }
}

TEST(GlyphPanel, WritesAPageWithAPictureInWindowsOfThePagesRowsOnAPanelRotatedAQuarterTurn) {
  Fixture fixture(bn::core::PanelTurn::kClockwise);
  GlyphPanel& panel = fixture.panel;
  Pictures pictures;
  panel.UsePictureRows(&pictures);
  ASSERT_TRUE(panel.PlacePicture(0, 0, 0, 4, 4));
  panel.Show(Change::kAnew);
  ASSERT_EQ(fixture.Finish(), Turn::kShown);
  // A row of the panel is 8 bytes, so the page is four windows, each two bytes
  // wide and as tall as the panel. The panel writes them into the new-image
  // plane for black and white, into both planes for the grays, and into the
  // old-image plane after the gray pass.
  std::size_t windows = 0;
  for (const FakeDisplay::Call& call : fixture.display.calls) {
    if (call.op == Op::kWrite) {
      EXPECT_EQ(call.window.rows, 48U);
      EXPECT_EQ(call.window.bytes, 2U);
      ++windows;
    }
  }
  EXPECT_EQ(windows, 4U + (4U * 2U) + 4U);
  // A page without a picture.
  fixture.display.calls.clear();
  panel.Clear();
  EXPECT_EQ(panel.Pictures(), 0U);
  panel.Place(fixture.letter, 20, 12);
  panel.Show(Change::kAnew);
  ASSERT_EQ(fixture.Finish(), Turn::kShown);
  for (const FakeDisplay::Call& call : fixture.display.calls) {
    if (call.op == Op::kWrite) {
      EXPECT_EQ(call.window.bytes, 0U);  // Whole rows.
    }
  }
}

TEST(GlyphPanel, WritesATurnedPageWithAPictureOnlyIntoTheNewImagePlaneAndShowsItWithAFastRefresh) {
  const bn::core::PanelTurn turn = bn::core::PanelTurn::kClockwise;
  Fixture fixture(turn);
  GlyphPanel& panel = fixture.panel;
  Pictures pictures;
  panel.UsePictureRows(&pictures);
  panel.Clear();
  ASSERT_TRUE(panel.PlacePicture(1, 4, 6, 9, 12));
  panel.Show(Change::kAnew);
  ASSERT_EQ(fixture.Finish(), Turn::kShown);
  panel.Clear();
  ASSERT_TRUE(panel.PlacePicture(2, 30, 20, 9, 12));
  const std::size_t from = fixture.display.calls.size();
  panel.Show(Change::kTurn);
  ASSERT_EQ(fixture.Finish(), Turn::kShown);
  EXPECT_EQ(panel.Mode(), RefreshMode::kFast);
  EXPECT_EQ(fixture.WrittenBefore(DisplayPlane::kNew, from), 4U);
  EXPECT_EQ(fixture.WrittenBefore(DisplayPlane::kOld, from), 0U);
  const std::size_t pageWidth = panel.PageWidth();
  const std::size_t pageHeight = panel.PageHeight();
  for (std::size_t y = 0; y < pageHeight; ++y) {
    for (std::size_t x = 0; x < pageWidth; ++x) {
      std::uint8_t ink = 0;
      if (x >= 30 && x < 39 && y >= 20 && y < 32) {
        ink = Pictures::InkAt(2, static_cast<std::uint32_t>(x - 30), static_cast<std::uint32_t>(y - 20));
      }
      const auto [px, py] = OnPanel(turn, pageWidth, pageHeight, x, y);
      ASSERT_EQ(fixture.display.LevelAt(px, py), LevelFor(ink)) << "at " << x << "," << y;
    }
  }
}

// A panel of 64 by 48 pixels that only stores a pointer to the page to show. A
// test requests the page's strips itself.
class KeepingDisplay final : public bn::core::Display {
 public:
  bn::core::DisplaySize Size() const noexcept override { return {.width = 64, .height = 48}; }
  bn::core::PanelTurn ReadingTurn() const noexcept override { return turn; }
  std::uint32_t Levels() const noexcept override { return 4; }
  std::size_t MostPlaneStripBytes() const noexcept override { return mostPlaneStripBytes; }
  [[nodiscard]] bool Start() noexcept override { return true; }
  [[nodiscard]] bool Show(bn::core::PanelPicture& picture, RefreshMode /*mode*/,
                          std::uint64_t /*restAfterUs*/) noexcept override {
    page = &picture;
    return true;
  }
  void Tick(std::uint64_t /*untilUs*/) noexcept override {}
  bool Busy() const noexcept override { return false; }
  bool WorkWaiting() const noexcept override { return false; }
  bool Holding() const noexcept override { return true; }
  bool Abandon() noexcept override { return true; }
  void Hurry() noexcept override {}
  bool Failed() const noexcept override { return false; }
  const bn::core::ShowReport& LastShow() const noexcept override { return report; }
  [[nodiscard]] bool Sleep() noexcept override { return true; }

  bn::core::PanelTurn turn = bn::core::PanelTurn::kNone;
  std::size_t mostPlaneStripBytes = 0;
  bn::core::PanelPicture* page = nullptr;
  bn::core::ShowReport report;
};

// The bits of a strip for a plane with each rule.
struct EveryPlane {
  explicit EveryPlane(const bn::core::PanelRect& rect) : rowBytes((std::size_t{rect.columns} + 7) / 8) {
    for (std::size_t i = 0; i < kRules.size(); ++i) {
      bits[i].resize(rowBytes * rect.rows);
      strips[i] = {.rule = kRules[i], .bits = bits[i]};
    }
  }
  bool Bit(std::size_t plane, std::size_t column, std::size_t row) const {
    return (bits[plane][(row * rowBytes) + (column / 8)] & (0x80U >> (column % 8))) != 0;
  }

  static constexpr std::array kRules{bn::core::PlaneRule::kWhite, bn::core::PlaneRule::kLight,
                                     bn::core::PlaneRule::kDarkGray, bn::core::PlaneRule::kEitherGray};
  std::size_t rowBytes;
  std::array<std::vector<std::uint8_t>, kRules.size()> bits;
  std::array<bn::core::PlaneStrip, kRules.size()> strips;
};

TEST(GlyphPanel, WritesTheBitsOfEachStripThatMatchItsLevels) {
  const Fixture fixture;
  Pictures pictures;
  for (const bn::core::PanelTurn turn : bn::test::kPanelTurns) {
    for (const bool withPicture : {false, true}) {
      KeepingDisplay display;
      display.turn = turn;
      SteppingClock clock;
      GlyphPanel panel(display, clock, fixture.fonts);
      ASSERT_TRUE(panel.Start());
      panel.UsePictureRows(&pictures);
      panel.Place(fixture.mixed, 6, 20);
      panel.PlaceInk({.left = 30, .top = 25, .width = 9, .height = 20});
      if (withPicture) {
        ASSERT_TRUE(panel.PlacePicture(1, 20, 5, 11, 22));
      }
      panel.Show(Change::kAnew);
      ASSERT_NE(display.page, nullptr);
      bn::core::PanelPicture& page = *display.page;
      std::size_t graysSeen = 0;
      for (std::size_t index = 0; index < page.StripCount(); ++index) {
        SCOPED_TRACE(testing::Message() << "turn " << int{std::to_underlying(turn)} << ", strip " << index);
        const bn::core::PanelRect rect = page.StripRect(index);
        const std::span<const std::uint8_t> levels = page.Strip(index);
        const std::size_t levelRowBytes = bn::core::PixelRowBytes(rect.columns, 4);
        ASSERT_EQ(levels.size(), levelRowBytes * rect.rows);
        EveryPlane planes(rect);
        const bn::core::StripBits written = page.WriteBits(index, planes.strips);
        bool gray = false;
        for (std::size_t row = 0; row < rect.rows; ++row) {
          for (std::size_t column = 0; column < rect.columns; ++column) {
            const std::uint32_t four = levels[(row * levelRowBytes) + (column / 4)];
            const std::uint32_t level = (four >> (6 - (column % 4 * 2))) & 3U;
            gray = gray || level == 1 || level == 2;
            for (std::size_t plane = 0; plane < EveryPlane::kRules.size(); ++plane) {
              ASSERT_EQ(planes.Bit(plane, column, row), bn::test::InPlane(EveryPlane::kRules.at(plane), level))
                  << "plane " << plane << " at " << column << "," << row;
            }
          }
        }
        EXPECT_EQ(written, gray ? bn::core::StripBits::kGrays : bn::core::StripBits::kNoGrays);
        graysSeen += gray ? 1 : 0;
      }
      EXPECT_GT(graysSeen, 0U);
      EXPECT_LT(graysSeen, page.StripCount());
    }
  }
}

TEST(GlyphPanel, HoldsTheLevelsOfABandOnlyIfThePanelMayRequestThem) {
  const Fixture fixture;
  // Each of the three bands has 16 rows of 64 pixels, which are 128 bytes of a
  // plane.
  for (const std::size_t most : {0U, 127U, 128U}) {
    KeepingDisplay display;
    display.mostPlaneStripBytes = most;
    SteppingClock clock;
    GlyphPanel panel(display, clock, fixture.fonts);
    ASSERT_TRUE(panel.Start());
    panel.Place(fixture.letter, 6, 20);
    panel.Show(Change::kAnew);
    ASSERT_NE(display.page, nullptr);
    EXPECT_EQ(display.page->Strip(0).empty(), most == 128) << most;
    EveryPlane planes(display.page->StripRect(0));
    EXPECT_EQ(display.page->WriteBits(0, planes.strips), bn::core::StripBits::kNoGrays);
    EXPECT_FALSE(planes.Bit(0, 6, 12));
    EXPECT_TRUE(planes.Bit(0, 5, 12));
    // Without its memory, the glyph panel can supply neither levels nor bits.
    panel.GiveBackMemory();
    EXPECT_TRUE(display.page->Strip(0).empty());
    EXPECT_EQ(display.page->WriteBits(0, planes.strips), bn::core::StripBits::kNotWritten);
  }
}

TEST(GlyphPanel, ShowsAPageWhoseBandsAreLargerThanThePlanePanelRequestsAsBits) {
  Fixture fixture;
  // A band has 16 rows of 1,100 pixels.
  constexpr std::size_t kWide = 1100;
  static_assert(16 * ((kWide + 7) / 8) > bn::hw::PlanePanel::kChunkBytes);
  fixture.display.Resize({.width = kWide, .height = 40});
  GlyphPanel panel(fixture.planes, fixture.clock, fixture.fonts);
  ASSERT_TRUE(panel.Start());
  panel.Place(fixture.gray, 1080, 20);
  panel.Show(Change::kAnew);
  for (int turn = 0; turn < 1000 && !panel.Idle(); ++turn) {
    fixture.display.busy = false;
    static_cast<void>(panel.Tick(fixture.clock.NowUs() + 1000, false));
  }
  ASSERT_TRUE(panel.Idle());
  for (std::size_t y = 0; y < 40; ++y) {
    for (std::size_t x = 0; x < kWide; ++x) {
      const bool inGlyph = x >= 1080 && x < 1088 && y >= 10 && y < 20;
      ASSERT_EQ(fixture.display.LevelAt(x, y), LevelFor(inGlyph ? 1 : 0)) << x << "," << y;
    }
  }
}

TEST(GlyphPanel, LeavesAsPaperAPictureRowThatIsNotAvailable) {
  Fixture fixture;
  GlyphPanel& panel = fixture.panel;
  Pictures pictures;
  pictures.refused = 2;
  panel.UsePictureRows(&pictures);
  ASSERT_TRUE(panel.PlacePicture(0, 10, 10, 8, 4));
  panel.Show(Change::kAnew);
  ASSERT_EQ(fixture.Finish(), Turn::kShown);
  for (std::size_t x = 10; x < 18; ++x) {
    EXPECT_EQ(fixture.display.LevelAt(x, 12), 3) << x;
    EXPECT_EQ(fixture.display.LevelAt(x, 13), LevelFor(Pictures::InkAt(0, static_cast<std::uint32_t>(x - 10), 3)));
  }
}

TEST(GlyphPanel, MakesAPicturesGraysBlackOrWhiteOnAPanelOfTwoLevels) {
  Fixture fixture(bn::core::PanelTurn::kNone, 2);
  GlyphPanel& panel = fixture.panel;
  Pictures pictures;
  panel.UsePictureRows(&pictures);
  ASSERT_TRUE(panel.PlacePicture(0, 10, 10, 8, 4));
  panel.Show(Change::kAnew);
  ASSERT_EQ(fixture.Finish(), Turn::kShown);
  EXPECT_FALSE(panel.GrayShown());
  EXPECT_EQ(fixture.display.Count(Op::kGrayRefresh), 0U);
  for (std::size_t y = 10; y < 14; ++y) {
    for (std::size_t x = 10; x < 18; ++x) {
      const std::uint8_t ink =
          Pictures::InkAt(0, static_cast<std::uint32_t>(x - 10), static_cast<std::uint32_t>(y - 10));
      EXPECT_EQ(fixture.display.LevelAt(x, y), ink >= 2 ? 0 : 1) << x << "," << y;
    }
  }
}

TEST(GlyphPanel, PlacesNoPictureItCannotDrawAndKeepsNoneWhollyOffThePage) {
  Fixture fixture;
  GlyphPanel& panel = fixture.panel;
  // No object supplies the rows.
  EXPECT_FALSE(panel.PlacePicture(0, 0, 0, 4, 4));
  Pictures pictures;
  panel.UsePictureRows(&pictures);
  // Empty, or wider than the page.
  EXPECT_FALSE(panel.PlacePicture(0, 0, 0, 0, 4));
  EXPECT_FALSE(panel.PlacePicture(0, 0, 0, 4, 0));
  EXPECT_FALSE(panel.PlacePicture(0, 0, 0, static_cast<std::uint16_t>(panel.PageWidth() + 1), 4));
  // Completely off the page.
  EXPECT_TRUE(panel.PlacePicture(0, panel.PageWidth(), 0, 4, 4));
  EXPECT_TRUE(panel.PlacePicture(0, -4, 0, 4, 4));
  EXPECT_TRUE(panel.PlacePicture(0, 0, panel.PageHeight(), 4, 4));
  EXPECT_TRUE(panel.PlacePicture(0, 0, -4, 4, 4));
  EXPECT_EQ(panel.Pictures(), 0U);
  for (std::size_t i = 0; i < GlyphPanel::kMostPictures; ++i) {
    EXPECT_TRUE(panel.PlacePicture(static_cast<std::uint32_t>(i), 0, static_cast<std::int32_t>(i * 5), 4, 4));
  }
  EXPECT_FALSE(panel.PlacePicture(99, 0, 45, 4, 2));
  EXPECT_EQ(panel.Pictures(), GlyphPanel::kMostPictures);
  // A picture partly off the page: the panel requests only rows on the page.
  panel.Clear();
  EXPECT_TRUE(panel.PlacePicture(3, -2, -3, 8, 6));
  panel.Show(Change::kAnew);
  ASSERT_EQ(fixture.Finish(), Turn::kShown);
  ASSERT_FALSE(pictures.asked.empty());
  EXPECT_EQ(pictures.asked.front().y, 3U);
  EXPECT_EQ(fixture.display.LevelAt(0, 0), LevelFor(Pictures::InkAt(3, 2, 3)));
}

TEST(GlyphPanel, LeavesOutWhatReachesARowAndBelowAndCutsAPictureShortThere) {
  Fixture fixture(bn::core::PanelTurn::kNone);
  GlyphPanel& panel = fixture.panel;
  Pictures pictures;
  panel.UsePictureRows(&pictures);
  const std::vector<std::uint8_t> bitmaps(64, 0xFF);
  panel.UseBitmaps(bitmaps);
  // One bitmap above row 20, one that reaches row 20, and one below it.
  panel.PlaceBitmap(0, 4, 4, 0, 10);
  panel.PlaceBitmap(0, 4, 6, 10, 15);
  panel.PlaceBitmap(0, 4, 4, 20, 30);
  // One picture across row 20, and one below it.
  ASSERT_TRUE(panel.PlacePicture(0, 2, 12, 10, 20));
  ASSERT_TRUE(panel.PlacePicture(1, 2, 25, 10, 5));
  panel.LeaveOutFrom(20);
  ASSERT_EQ(panel.Glyphs().size(), 1U);
  EXPECT_EQ(panel.Glyphs()[0].y, 10);
  EXPECT_EQ(panel.Pictures(), 1U);
  // Only the first 8 rows of the first picture are above row 20.
  panel.Show(Change::kAnew);
  ASSERT_EQ(fixture.Finish(), Turn::kShown);
  for (const Pictures::Asked& asked : pictures.asked) {
    EXPECT_EQ(asked.index, 0U);
    EXPECT_LT(asked.y, 8U);
  }
  EXPECT_FALSE(pictures.asked.empty());
}

TEST(GlyphPanel, LeavesOutOnlyTheGlyphsLastMarkedAsPassing) {
  Fixture fixture;
  GlyphPanel& panel = fixture.panel;
  const auto lefts = [&panel] {
    std::vector<int> found;
    for (const GlyphPanel::Placed& placed : panel.Glyphs()) {
      found.push_back(placed.x);
    }
    return found;
  };
  const std::vector<std::uint8_t> bitmaps(64, 0xFF);
  panel.UseBitmaps(bitmaps);
  const auto place = [&panel](std::int32_t left) { panel.PlaceBitmap(0, 4, 4, left, 10); };
  place(0);
  place(5);
  place(10);
  panel.MarkPassing(1);
  place(15);
  panel.LeaveOutPassing();
  EXPECT_EQ(lefts(), (std::vector<int>{0, 15}));
  panel.LeaveOutPassing();
  EXPECT_EQ(lefts(), (std::vector<int>{0, 15}));
  // Clear() and LeaveOutFrom() drop the marks.
  panel.MarkPassing(0);
  panel.Clear();
  place(0);
  panel.LeaveOutPassing();
  EXPECT_EQ(lefts(), (std::vector<int>{0}));
  panel.MarkPassing(0);
  panel.LeaveOutFrom(30);
  panel.LeaveOutPassing();
  EXPECT_EQ(lefts(), (std::vector<int>{0}));
}

TEST(GlyphPanel, CutsARectangleShortWhereItLeavesOutTheRowsFromThereDown) {
  Fixture fixture;
  GlyphPanel& panel = fixture.panel;
  panel.PlaceInk({.left = 2, .top = 10, .width = 4, .height = 5});
  panel.PlaceInk({.left = 10, .top = 10, .width = 4, .height = 20});
  panel.Invert({.left = 20, .top = 19, .width = 4, .height = 20});
  panel.PlaceInk({.left = 30, .top = 20, .width = 4, .height = 5});
  panel.LeaveOutFrom(20);
  ASSERT_EQ(panel.Glyphs().size(), 3U);
  EXPECT_EQ(panel.Glyphs()[0].height, 5);
  EXPECT_EQ(panel.Glyphs()[1].height, 10);
  EXPECT_EQ(panel.Glyphs()[2].height, 1);
}

}  // namespace
