#include "reader/sleep_drawer.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "bundle_builder.h"
#include "core/block_file.h"
#include "core/clock.h"
#include "core/storage.h"
#include "core/trace_stream.h"
#include "display_fakes.h"
#include "draw/font.h"
#include "epub/bundle.h"
#include "font_image.h"
#include "hw/plane_panel.h"
#include "layout/face_measure.h"
#include "layout/face_setting.h"
#include "layout/reading_choices.h"
#include "picture_books.h"
#include "png_builder.h"
#include "reader/asleep_line.h"
#include "reader/page_pictures.h"
#include "storage_fakes.h"
#include "stream_fakes.h"
#include "trace_fakes.h"
#include "ui/glyph_panel.h"
#include "ui/menu_drawer.h"

namespace {

using bn::reader::SleepDrawer;
using bn::test::PictureFile;
using bn::ui::GlyphPanel;
using Drawn = SleepDrawer::Drawn;
using Placed = GlyphPanel::Placed;

// A clock that advances a little each time it is read.
class SteppingClock final : public bn::core::Clock {
 public:
  std::uint64_t NowUs() noexcept override {
    now += 10;
    return now;
  }
  std::uint64_t now = 0;
};

// A PNG `width` by `height`, all of it black.
std::vector<std::uint8_t> BlackPng(std::uint32_t width, std::uint32_t height) {
  bn::test::PngPicture picture;
  picture.width = width;
  picture.height = height;
  picture.rows.assign(std::size_t{width} * height, 0);
  const std::vector<std::uint8_t> filters(height, 0);
  return bn::test::PngFor(picture, filters);
}

// A book's pictures: `others` that are not its cover, and then the cover.
std::vector<PictureFile> CoverAfter(std::size_t others, std::vector<std::uint8_t> cover) {
  std::vector<PictureFile> files;
  files.reserve(others + 1);
  for (std::size_t i = 0; i < others; ++i) {
    files.push_back({.name = "OEBPS/" + std::to_string(i) + ".png", .bytes = BlackPng(2, 2)});
  }
  files.push_back({.name = "OEBPS/cover.png", .bytes = std::move(cover), .cover = true});
  return files;
}

// How many characters of `text` are drawn as a glyph: all but the spaces.
std::size_t Letters(std::string_view text) {
  return static_cast<std::size_t>(std::ranges::count_if(text, [](char letter) { return letter != ' '; }));
}

// A page 400 by 600 pixels with a margin of 10, in a face at size 20, plain
// and bold, whose every character but the space has a glyph; a card; and the
// book's bundle, once Open() opens it.
struct Fixture {
  static constexpr std::uint16_t kMargin = 10;
  static constexpr std::uint16_t kWidth = 400;
  static constexpr std::uint16_t kHeight = 600;

  Fixture() {
    std::vector<bn::test::ImageFace> faces;
    for (const std::uint8_t style : {std::uint8_t{0}, bn::draw::kBold}) {
      bn::test::ImageFace face = bn::test::EmptyFace(0, style, 20);
      for (std::uint32_t letter = '!'; letter <= '~'; ++letter) {
        face.glyphs[letter] = bn::test::Block(40, 8, 12, 3);
      }
      face.glyphs[' '] = bn::test::Blank(20);
      faces.push_back(face);
    }
    image = bn::test::FontImageBytes(faces);
    EXPECT_EQ(fonts.Open(std::span<const std::uint8_t>(image)), bn::draw::FontStatus::kOk);
    bn::layout::ReadingChoices choices;
    choices.size = 20;
    choices.pageWidth = kWidth;
    choices.pageHeight = kHeight;
    choices.pageMargin = kMargin;
    EXPECT_TRUE(setting.Choose(choices));
    display.present = true;
    display.levels = 4;
    display.Resize({.width = kWidth, .height = kHeight});
    EXPECT_TRUE(panel.Start());
    panel.UsePictureRows(&pictures);
    EXPECT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
    EXPECT_EQ(storage.MakeDirectory("/pages"), bn::core::StorageStatus::kOk);
  }

  // Opens a book of three chapters with the pictures `files`.
  void Open(const std::vector<PictureFile>& files) {
    const std::vector<bn::test::BookChapter> chapters(3,
                                                      {.imported = true, .blocks = {bn::test::BookParagraph("text")}});
    ASSERT_TRUE(bn::test::PutPictureBook(storage, "/pages/book.epub", "/pages/book.bundle", files, chapters));
    OpenBundle();
  }

  // Opens a book of one chapter titled `title`, with no pictures.
  void OpenTitled(const std::string& title) {
    const std::vector<bn::test::BookChapter> chapters = {
        {.imported = true, .blocks = {bn::test::BookParagraph("text")}}};
    ASSERT_TRUE(bn::test::WriteBundle(storage, "/pages/book.bundle", chapters, 700, {}, {}, {},
                                      {.title = title, .contents = {}}));
    OpenBundle();
  }

  void OpenBundle() {
    ASSERT_EQ(file.Open(storage, "/pages/book.bundle", bn::core::OpenMode::kRead), bn::core::StorageStatus::kOk);
    ASSERT_EQ(bundle.Open(file), bn::epub::BundleStatus::kOk);
    pictures.Book(bundle, "/pages/book.epub");
  }

  SleepDrawer::Page Page(std::uint16_t margin = kMargin) {
    return {.bundle = bundle, .chapter = chapter, .pictures = pictures, .margin = margin};
  }

  // Steps until the drawer is done, each step with no time to spare, and
  // counts the steps.
  Drawn Run(std::uint16_t margin = kMargin) {
    for (steps = 1; steps < 100'000; ++steps) {
      const Drawn drawn = drawer.Step(Page(margin), 0);
      if (drawn != Drawn::kWorking) {
        return drawn;
      }
    }
    return Drawn::kWorking;
  }

  // Whether the drawer logged `line`.
  bool Said(std::string_view line) const {
    return std::ranges::any_of(bn::test::ParseStream(sink.received), [line](const bn::test::StreamItem& item) {
      return item.isFrame && item.type == bn::core::FrameType::kText && item.Text() == line;
    });
  }

  // How many of the panel's glyphs are characters of a font, and not the
  // lines that the menu drawer draws.
  std::size_t Glyphs() const {
    return static_cast<std::size_t>(std::ranges::count(panel.Glyphs(), Placed::Kind::kGlyph, &Placed::kind));
  }

  // Whether the list holds, glyph for glyph, the note titled "Asleep" whose text
  // is `text`. It draws that note to compare, which the list holds afterward.
  bool HoldsPlainPage(std::string_view text) {
    const std::vector<Placed> drawn(panel.Glyphs().begin(), panel.Glyphs().end());
    menuDrawer.DrawNote("Asleep", text, panel, kMargin);
    return std::ranges::equal(drawn, panel.Glyphs());
  }

  // Shows on the display what the list holds, and finishes each refresh at
  // once. False if the panel does not show it.
  bool Show() {
    panel.Show(GlyphPanel::Change::kAnew);
    for (int turn = 0; turn < 100'000; ++turn) {
      display.busy = false;
      const GlyphPanel::Turn came = panel.Tick(clock.NowUs() + 1000, false);
      if (came != GlyphPanel::Turn::kWorking && came != GlyphPanel::Turn::kWaiting) {
        return came == GlyphPanel::Turn::kShown;
      }
    }
    return false;
  }

  // The box that holds every pixel above row `below` of the display that is
  // not paper: its left, top, width and height, all 0 if there is none.
  std::array<std::int32_t, 4> InkedBox(std::int32_t below) const {
    std::int32_t left = kWidth;
    std::int32_t top = kHeight;
    std::int32_t right = -1;
    std::int32_t bottom = -1;
    for (std::int32_t y = 0; y < below; ++y) {
      for (std::int32_t x = 0; x < kWidth; ++x) {
        if (display.LevelAt(static_cast<std::size_t>(x), static_cast<std::size_t>(y)) != 3) {
          left = std::min(left, x);
          top = std::min(top, y);
          right = std::max(right, x);
          bottom = std::max(bottom, y);
        }
      }
    }
    return right < 0 ? std::array<std::int32_t, 4>{}
                     : std::array<std::int32_t, 4>{left, top, right - left + 1, bottom - top + 1};
  }

  std::vector<std::uint8_t> image;
  bn::draw::FontImage fonts;
  bn::layout::FaceMeasure measure;
  bn::layout::FaceSetting setting{fonts, measure};
  SteppingClock clock;
  bn::test::FakeDisplay display;
  bn::hw::PlanePanel planes{display, clock};
  GlyphPanel panel{planes, clock, fonts};
  bn::ui::MenuDrawer menuDrawer{setting, measure};
  bn::test::FakeStorage storage;
  std::array<std::uint8_t, 4096> buffer{};
  bn::core::BlockFile file{buffer};
  alignas(4) std::array<std::uint8_t, bn::epub::kBundlePageBytes> bundlePage{};
  bn::epub::Bundle bundle{bundlePage};
  bn::reader::PagePictures pictures{storage, clock, "/cache", 4, kWidth};
  std::optional<std::size_t> chapter;
  bn::test::TraceFixture<64> trace;
  bn::test::FakeSink sink;
  bn::core::TraceStream stream{trace.tracer, sink};
  SleepDrawer drawer{clock, stream, menuDrawer, panel};
  int steps = 0;
};

// What the plain page says with no book open.
constexpr std::string_view kPlainWords = "Asleep Hold the power button to wake.";

TEST(SleepDrawer, MakesTheCoverAsLargeAsFitsAndPlacesItAboveTheLine) {
  Fixture fixture;
  ASSERT_NO_FATAL_FAILURE(fixture.Open(CoverAfter(1, BlackPng(95, 50))));
  ASSERT_TRUE(fixture.drawer.BeginCover(fixture.bundle));
  ASSERT_EQ(fixture.Run(), Drawn::kMade);
  ASSERT_TRUE(fixture.drawer.PlaceCover(fixture.Page()));
  // The second picture, as wide as the 380 pixels between the margins.
  ASSERT_EQ(fixture.pictures.Count(), 1U);
  EXPECT_EQ(fixture.pictures.Number(0), 1U);
  EXPECT_EQ(fixture.pictures.Width(0), 380U);
  EXPECT_EQ(fixture.pictures.Height(0), 200U);
  EXPECT_EQ(fixture.panel.Pictures(), 1U);
  EXPECT_EQ(fixture.Glyphs(), Letters(bn::reader::kAsleepLine));
}

TEST(SleepDrawer, CentersTheCoverInTheRoomAboveTheLineAndKeepsItOffTheLine) {
  // Where the line begins, and the height for the cover: from the margin to a
  // gap above the line.
  Fixture caption;
  const std::int32_t line = caption.menuDrawer.DrawCaption(bn::reader::kAsleepLine, caption.panel, Fixture::kMargin);
  const std::int32_t room = line - (line / 32) - Fixture::kMargin;
  ASSERT_GT(line / 32, 1);
  struct Cover {
    std::uint32_t width;
    std::uint32_t height;
    bool fillsTheHeight;
  };
  // A wide cover, as wide as the page's text, and a tall one, as high as the
  // room.
  for (const Cover& cover : {Cover{.width = 95, .height = 50, .fillsTheHeight = false},
                             Cover{.width = 10, .height = 100, .fillsTheHeight = true}}) {
    Fixture fixture;
    ASSERT_NO_FATAL_FAILURE(fixture.Open(CoverAfter(0, BlackPng(cover.width, cover.height))));
    ASSERT_TRUE(fixture.drawer.BeginCover(fixture.bundle));
    ASSERT_EQ(fixture.Run(), Drawn::kMade);
    ASSERT_TRUE(fixture.drawer.PlaceCover(fixture.Page()));
    ASSERT_TRUE(fixture.Show());
    const std::int32_t width = fixture.pictures.Width(0);
    const std::int32_t height = fixture.pictures.Height(0);
    EXPECT_EQ(height == room, cover.fillsTheHeight) << height << " of " << room;
    const std::array<std::int32_t, 4> expected = {(Fixture::kWidth - width) / 2,
                                                  Fixture::kMargin + ((room - height) / 2), width, height};
    EXPECT_EQ(fixture.InkedBox(line), expected) << cover.width << " by " << cover.height;
  }
}

TEST(SleepDrawer, FindsTheCoverOfAnEarlierSleepWithoutTheEpub) {
  Fixture fixture;
  ASSERT_NO_FATAL_FAILURE(fixture.Open(CoverAfter(1, BlackPng(200, 100))));
  const auto epubReads = [&fixture] {
    return std::ranges::count_if(fixture.storage.reads,
                                 [](const auto& read) { return read.path == "/pages/book.epub"; });
  };
  // Each margin leaves a room of its own, and the cache keeps the cover for both.
  constexpr std::uint16_t kWider = 30;
  for (const bool again : {false, true}) {
    for (const std::uint16_t margin : {Fixture::kMargin, kWider}) {
      fixture.pictures.GiveBackMemory();
      fixture.storage.reads.clear();
      ASSERT_TRUE(fixture.drawer.BeginCover(fixture.bundle));
      ASSERT_EQ(fixture.Run(margin), Drawn::kMade);
      EXPECT_TRUE(fixture.drawer.PlaceCover(fixture.Page(margin)));
      EXPECT_EQ(fixture.pictures.Width(0), Fixture::kWidth - (2 * margin));
      EXPECT_EQ(fixture.pictures.Made(0), !again);
      EXPECT_EQ(epubReads() == 0, again) << margin;
    }
  }
}

TEST(SleepDrawer, ReadsABoundedNumberOfPicturesRecordsInAStep) {
  Fixture fixture;
  constexpr std::size_t kOthers = (2 * SleepDrawer::kCoverRecordsPerStep) + 3;
  ASSERT_NO_FATAL_FAILURE(fixture.Open(CoverAfter(kOthers, BlackPng(40, 40))));
  ASSERT_TRUE(fixture.drawer.BeginCover(fixture.bundle));
  for (int step = 0; step < 2; ++step) {
    EXPECT_EQ(fixture.drawer.Step(fixture.Page(), 0), Drawn::kWorking);
    EXPECT_EQ(fixture.pictures.Count(), 0U) << step;
  }
  // The third step reaches the cover.
  EXPECT_EQ(fixture.drawer.Step(fixture.Page(), 0), Drawn::kWorking);
  ASSERT_EQ(fixture.pictures.Count(), 1U);
  EXPECT_EQ(fixture.pictures.Number(0), kOthers);
  EXPECT_EQ(fixture.Run(), Drawn::kMade);
  EXPECT_TRUE(fixture.drawer.PlaceCover(fixture.Page()));
}

TEST(SleepDrawer, MakesTheCoverOverManyStepsAndInOneWithTimeToSpare) {
  Fixture fixture;
  ASSERT_NO_FATAL_FAILURE(fixture.Open(CoverAfter(0, BlackPng(200, 200))));
  ASSERT_TRUE(fixture.drawer.BeginCover(fixture.bundle));
  ASSERT_EQ(fixture.Run(), Drawn::kMade);
  EXPECT_GT(fixture.steps, 3);

  Fixture quick;
  ASSERT_NO_FATAL_FAILURE(quick.Open(CoverAfter(0, BlackPng(200, 200))));
  ASSERT_TRUE(quick.drawer.BeginCover(quick.bundle));
  EXPECT_EQ(quick.drawer.Step(quick.Page(), 1'000'000'000), Drawn::kWorking);
  EXPECT_EQ(quick.drawer.Step(quick.Page(), 1'000'000'000), Drawn::kMade);
}

TEST(SleepDrawer, BeginsNoCoverWithoutABookThatHasPictures) {
  constexpr std::string_view kWhy = "book: asleep: no book with pictures is open, so the screen shows a plain page";
  Fixture none;
  EXPECT_FALSE(none.drawer.BeginCover(none.bundle));
  EXPECT_TRUE(none.Said(kWhy));
  Fixture fixture;
  ASSERT_NO_FATAL_FAILURE(fixture.Open({}));
  EXPECT_FALSE(fixture.drawer.BeginCover(fixture.bundle));
  EXPECT_TRUE(fixture.Said(kWhy));
  EXPECT_TRUE(fixture.panel.Glyphs().empty());
}

TEST(SleepDrawer, DrawsThePlainPageForABookWhosePicturesHaveNoCover) {
  Fixture fixture;
  ASSERT_NO_FATAL_FAILURE(fixture.Open({{.name = "OEBPS/a.png", .bytes = BlackPng(4, 4)}}));
  ASSERT_TRUE(fixture.drawer.BeginCover(fixture.bundle));
  EXPECT_EQ(fixture.Run(), Drawn::kPlain);
  EXPECT_EQ(fixture.steps, 1);
  EXPECT_TRUE(fixture.Said("book: asleep: the book has no cover, so the screen shows a plain page"));
  EXPECT_EQ(fixture.Glyphs(), Letters(kPlainWords));
}

TEST(SleepDrawer, DrawsThePlainPageForACoverThatCannotBeMade) {
  Fixture fixture;
  ASSERT_NO_FATAL_FAILURE(fixture.Open(CoverAfter(0, {'n', 'o', 't', ' ', 'a', ' ', 'P', 'N', 'G'})));
  ASSERT_TRUE(fixture.drawer.BeginCover(fixture.bundle));
  ASSERT_EQ(fixture.Run(), Drawn::kMade);
  EXPECT_FALSE(fixture.drawer.PlaceCover(fixture.Page()));
  EXPECT_TRUE(fixture.Said("book: asleep: the cover cannot be shown, so the screen shows a plain page"));
  EXPECT_EQ(fixture.pictures.Count(), 0U);
  EXPECT_EQ(fixture.panel.Pictures(), 0U);
  EXPECT_EQ(fixture.Glyphs(), Letters(kPlainWords));
}

TEST(SleepDrawer, DrawsThePlainPageWhereThePageHasNoRoomForTheCover) {
  Fixture fixture;
  ASSERT_NO_FATAL_FAILURE(fixture.Open(CoverAfter(0, BlackPng(40, 40))));
  ASSERT_TRUE(fixture.drawer.BeginCover(fixture.bundle));
  // Margins that meet in the middle of the page.
  EXPECT_EQ(fixture.Run(Fixture::kWidth / 2), Drawn::kPlain);
  EXPECT_TRUE(fixture.Said("book: asleep: the page has no room for the cover, so the screen shows a plain page"));
  EXPECT_EQ(fixture.pictures.Count(), 0U);
}

TEST(SleepDrawer, LooksForTheCoverAgainFromTheFirstPictureEachTime) {
  Fixture fixture;
  // Two books, one after the other: the cover is the first one's third
  // picture, and the second one's only picture.
  for (const std::size_t others : {std::size_t{2}, std::size_t{0}}) {
    fixture.file.Close();
    ASSERT_NO_FATAL_FAILURE(fixture.Open(CoverAfter(others, BlackPng(40, 40))));
    ASSERT_TRUE(fixture.drawer.BeginCover(fixture.bundle));
    ASSERT_EQ(fixture.Run(), Drawn::kMade) << others;
    ASSERT_EQ(fixture.pictures.Count(), 1U) << others;
    EXPECT_EQ(fixture.pictures.Number(0), others);
    EXPECT_TRUE(fixture.drawer.PlaceCover(fixture.Page())) << others;
  }
}

TEST(SleepDrawer, AsksForAPressWhenTheDeviceWakesOnAPress) {
  Fixture fixture;
  auto page = fixture.Page();
  page.wake = bn::core::WakeGesture::kPress;
  fixture.drawer.DrawPlain(page);
  EXPECT_TRUE(fixture.HoldsPlainPage("Press the power button to wake."));
  const std::size_t plain = fixture.Glyphs();
  fixture.drawer.DrawBand(Fixture::kMargin, page.wake);
  EXPECT_EQ(fixture.Glyphs(), plain + Letters("Asleep. Press the power button to wake."));
}

TEST(SleepDrawer, SaysOnThePlainPageWhichBookAndChapterAreOpen) {
  Fixture fixture;
  fixture.drawer.DrawPlain(fixture.Page());
  EXPECT_EQ(fixture.Glyphs(), Letters(kPlainWords));
  EXPECT_TRUE(fixture.HoldsPlainPage("Hold the power button to wake."));
  // A chapter counts only in an open book.
  fixture.chapter = 1;
  fixture.drawer.DrawPlain(fixture.Page());
  EXPECT_TRUE(fixture.HoldsPlainPage("Hold the power button to wake."));
  ASSERT_NO_FATAL_FAILURE(fixture.Open({}));
  fixture.drawer.DrawPlain(fixture.Page());
  EXPECT_TRUE(fixture.HoldsPlainPage("Chapter 2 of 3. Hold the power button to wake."));

  Fixture titled;
  ASSERT_NO_FATAL_FAILURE(titled.OpenTitled("A Book"));
  titled.drawer.DrawPlain(titled.Page());
  EXPECT_TRUE(titled.HoldsPlainPage("A Book. Hold the power button to wake."));
  titled.chapter = 0;
  titled.drawer.DrawPlain(titled.Page());
  EXPECT_TRUE(titled.HoldsPlainPage("A Book. Chapter 1 of 1. Hold the power button to wake."));
}

TEST(SleepDrawer, PutsTheBandOverThePageThatTheListHolds) {
  Fixture fixture;
  fixture.menuDrawer.DrawNote("Title", "Some words.", fixture.panel, Fixture::kMargin);
  const std::size_t page = fixture.Glyphs();
  ASSERT_EQ(page, Letters("Title Some words."));
  fixture.drawer.DrawBand(Fixture::kMargin);
  EXPECT_EQ(fixture.Glyphs(), page + Letters(bn::reader::kAsleepLine));
}

}  // namespace
