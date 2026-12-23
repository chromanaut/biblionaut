#include "reader/page_drawer.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "bundle_builder.h"
#include "core/block_file.h"
#include "core/storage.h"
#include "core/trace_stream.h"
#include "display_fakes.h"
#include "draw/font.h"
#include "epub/bundle.h"
#include "epub/segment.h"
#include "font_image.h"
#include "hw/plane_panel.h"
#include "layout/chapter_pager.h"
#include "layout/face_measure.h"
#include "layout/face_setting.h"
#include "layout/line_breaker.h"
#include "layout/page_chooser.h"
#include "layout/paragraph_setter.h"
#include "reader/glyph_panel.h"
#include "reader/page_pictures.h"
#include "storage_fakes.h"
#include "stream_fakes.h"
#include "trace_fakes.h"

namespace {

using bn::layout::ChapterLine;
using bn::layout::PagerStatus;
using bn::reader::PageDrawer;
using bn::test::BookChapter;
using bn::test::BookParagraph;

// A clock that advances a little each time it is read.
class SteppingClock final : public bn::core::Clock {
 public:
  std::uint64_t NowUs() noexcept override {
    now += 10;
    return now;
  }
  std::uint64_t now = 0;
};

// A page 400 by 600 pixels with no margin, and a serif face at size 20 whose
// letters a to z are each a block of ink that advances the pen 10 pixels, and
// whose space advances it 5. The fixture writes a book onto a card, opens its
// first chapter, and holds the pager that lays out its pages.
struct Fixture {
  Fixture() {
    bn::test::ImageFace face = bn::test::EmptyFace(0, 0, 20);
    face.ascent = 16;
    face.descent = 5;
    face.lineHeight = 24;
    for (std::uint32_t letter = 'a'; letter <= 'z'; ++letter) {
      face.glyphs[letter] = bn::test::Block(40, 8, 10, 3);
    }
    face.glyphs[' '] = bn::test::Blank(20);
    image = bn::test::FontImageBytes({face});
    EXPECT_EQ(fonts.Open(std::span<const std::uint8_t>(image)), bn::draw::FontStatus::kOk);
    choices.size = 20;
    choices.pageWidth = 400;
    choices.pageHeight = 600;
    choices.pageMargin = 0;
    EXPECT_TRUE(setting.Choose(choices));
    display.present = true;
    display.levels = 4;
    display.Resize({.width = 400, .height = 600});
    EXPECT_TRUE(panel.Start());
    EXPECT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
    EXPECT_TRUE(drawer.Start());
  }

  // Writes a book of `chapters`, passing its text to the writer `cut` bytes at
  // a time, opens its first chapter, and lays out that chapter's first page.
  void Open(const std::vector<BookChapter>& chapters, std::size_t cut) {
    ASSERT_TRUE(bn::test::WriteBundle(storage, "/book.bundle", chapters, cut, {}, pictureFiles));
    ASSERT_EQ(file.Open(storage, "/book.bundle", bn::core::OpenMode::kRead), bn::core::StorageStatus::kOk);
    ASSERT_EQ(bundle.Open(file), bn::epub::BundleStatus::kOk);
    bn::epub::BundleChapter record;
    ASSERT_EQ(bundle.ReadChapter(0, record), bn::epub::BundleStatus::kOk);
    ASSERT_EQ(reader.BeginOpen(file, record), bn::epub::SegmentStatus::kOk);
    while (reader.Step()) {
    }
    ASSERT_EQ(reader.Status(), bn::epub::SegmentStatus::kOk);
    ASSERT_EQ(pager.BeginDown({}, choices.pageHeight), PagerStatus::kOk);
    while (pager.Step()) {
    }
    ASSERT_EQ(pager.Status(), PagerStatus::kOk);
    const std::span<const ChapterLine> set = pager.Lines();
    lines.assign(set.begin(), set.end());
  }

  void Begin() {
    drawer.Begin(reader, 0, lines, {.panel = panel, .own = own, .pictures = pictures}, 0, 0, choices.pageHeight);
  }

  std::vector<std::uint8_t> image;
  bn::draw::FontImage fonts;
  bn::layout::FaceMeasure measure;
  bn::layout::FaceSetting setting{fonts, measure};
  bn::layout::ReadingChoices choices;
  bn::test::TraceFixture<64> trace;
  bn::test::FakeSink sink;
  bn::core::TraceStream stream{trace.tracer, sink};
  bn::test::FakeStorage storage;
  SteppingClock clock;
  bn::test::FakeDisplay display;
  bn::hw::PlanePanel planes{display, clock};
  bn::reader::GlyphPanel panel{planes, clock, fonts};
  bn::reader::PagePictures pictures{storage, clock, "/.picture-cache", 4, 400};
  std::vector<std::uint8_t> own = std::vector<std::uint8_t>(16384);

  alignas(4) std::array<std::uint8_t, 4096> fileBuffer{};
  bn::core::BlockFile file{fileBuffer};
  alignas(4) std::array<std::uint8_t, bn::epub::kBundlePageBytes> bundlePage{};
  bn::epub::Bundle bundle{bundlePage};
  alignas(4) std::array<std::uint8_t, bn::epub::kBundlePageBytes> readerPage{};
  bn::epub::SegmentReader reader{readerPage};
  std::vector<bn::layout::LineBreaker::Node> nodes =
      std::vector<bn::layout::LineBreaker::Node>(bn::layout::LineBreaker::kUsualNodes);
  std::vector<bn::layout::ParagraphSetter::Record> records =
      std::vector<bn::layout::ParagraphSetter::Record>(bn::layout::ParagraphSetter::kUsualRecords);
  bn::layout::ParagraphSetter setter{nodes, records};
  std::vector<bn::layout::PageFromBottom::Entry> entries =
      std::vector<bn::layout::PageFromBottom::Entry>(bn::layout::PageFromBottom::kUsualEntries);
  std::vector<ChapterLine> pagerLines = std::vector<ChapterLine>(128);
  bn::layout::ChapterPager pager{reader, setter, measure, setting, entries, pagerLines};
  std::vector<ChapterLine> lines;
  std::vector<bn::epub::BundleFile> pictureFiles;  // The book's pictures.

  PageDrawer drawer{clock, stream, setting, measure};
};

// `count` words of four letters, with a space between each two.
std::string Words(std::size_t count) {
  std::string text;
  for (std::size_t i = 0; i < count; ++i) {
    text += i == 0 ? "abcd" : " abcd";
  }
  return text;
}

TEST(PageDrawer, PassesTheLinePlacerAtMostAFeedOfTextAStep) {
  Fixture fixture;
  // One paragraph of 800 words, more than a page, whose text the chapter holds
  // as an item of 4000 bytes.
  const std::string text = Words(800);
  BookChapter chapter;
  chapter.blocks.push_back(BookParagraph(text));
  fixture.Open({chapter}, 4000);
  ASSERT_GT(fixture.lines.size(), 1U);

  fixture.Begin();
  std::size_t most = 0;
  std::size_t steps = 0;
  bool done = false;
  while (!done && steps < 100000) {
    const std::size_t before = fixture.panel.Glyphs().size();
    done = fixture.drawer.Step();
    ++steps;
    most = std::max(most, fixture.panel.Glyphs().size() - before);
  }
  ASSERT_TRUE(done);
  // Each letter is one glyph, and every five bytes of text hold four letters.
  // That yields the most glyphs a feed can hold, and a step that passed the
  // placer one byte more could exceed it.
  constexpr std::size_t kMostLetters =
      ((PageDrawer::kFeedBytes / 5) * 4) + std::min<std::size_t>(PageDrawer::kFeedBytes % 5, 4);
  EXPECT_LE(most, kMostLetters);
  // The drawer did pass the text to the placer a feed at a time.
  EXPECT_GT(most, PageDrawer::kFeedBytes / 2);
  // The drawer places every letter of the page's lines, and nothing else.
  std::size_t letters = 0;
  for (const ChapterLine& line : fixture.lines) {
    ASSERT_EQ(line.block, 0U);
    ASSERT_LE(line.end, text.size());
    letters += static_cast<std::size_t>(
        std::count_if(text.begin() + line.begin, text.begin() + line.end, [](char c) { return c != ' '; }));
  }
  EXPECT_EQ(fixture.panel.Glyphs().size(), letters);
  EXPECT_EQ(fixture.drawer.Through(), fixture.lines.back().end);
  EXPECT_LT(fixture.drawer.Through(), text.size());
}

TEST(PageDrawer, ReportsWhereThePagesFirstBlockBeganInTheSource) {
  Fixture fixture;
  BookChapter chapter;
  chapter.blocks.push_back(BookParagraph("abcd abcd"));
  chapter.blocks.push_back(BookParagraph("abcd"));
  fixture.Open({chapter}, 700);

  fixture.Begin();
  EXPECT_FALSE(fixture.drawer.SourceKnown());
  EXPECT_FALSE(fixture.drawer.Through().has_value());
  while (!fixture.drawer.Step()) {
  }
  // In the test's bundles, the blocks begin 100 bytes apart in the source,
  // starting at 100.
  EXPECT_TRUE(fixture.drawer.SourceKnown());
  EXPECT_EQ(fixture.drawer.Source(), 100U);
  EXPECT_EQ(fixture.drawer.Through(), 13U);
  EXPECT_EQ(fixture.panel.Glyphs().size(), 12U);
  const PageDrawer::LeftOut& left = fixture.drawer.Left();
  EXPECT_EQ(left.letters + left.markers + left.pictures, 0U);
}

TEST(PageDrawer, ReportsAReadOfTheChapterThatTheCardFailsAndDrawsThePageWholeTheNextTime) {
  // A page of text, and a picture, whose record the drawer reads from the
  // chapter's directory.
  bn::epub::BundleFile picture;
  picture.kind = std::to_underlying(bn::epub::MediaType::kPng);
  std::size_t failed = 0;
  std::optional<std::size_t> glyphs;
  for (int after = 0; after < 100; ++after) {
    Fixture fixture;
    BookChapter chapter;
    chapter.blocks.push_back(BookParagraph(Words(40)));
    chapter.blocks.push_back(bn::test::BookPictureBlock(0, 40, 30));
    chapter.blocks.push_back(BookParagraph(Words(8)));
    // Text enough that the directory is not in the page of the segment that
    // holds the page's blocks.
    for (int more = 0; more < 4; ++more) {
      chapter.blocks.push_back(BookParagraph(Words(1000)));
    }
    fixture.pictureFiles = {picture};
    fixture.Open({chapter}, 700);
    ASSERT_TRUE(std::ranges::any_of(fixture.lines, [](const ChapterLine& line) { return line.block == 1; }));
    const auto draw = [&fixture] {
      fixture.Begin();
      for (int steps = 0; steps < 100000 && !fixture.drawer.Step(); ++steps) {
      }
    };
    if (!glyphs) {
      draw();
      ASSERT_EQ(fixture.drawer.ReadStatus(), bn::epub::SegmentStatus::kOk);
      ASSERT_TRUE(fixture.drawer.Through().has_value());
      glyphs = fixture.panel.Glyphs().size();
    }
    fixture.storage.failReadAfter = after;
    draw();
    fixture.storage.failReadAfter = -1;
    if (fixture.storage.readsFailed == 0) {
      break;  // Drawing the page makes no more reads than `after`.
    }
    ++failed;
    EXPECT_EQ(fixture.drawer.ReadStatus(), bn::epub::SegmentStatus::kStoreFailed) << "read " << after;
    EXPECT_FALSE(fixture.drawer.Through().has_value()) << "read " << after;
    ASSERT_EQ(fixture.file.Reopen(fixture.storage, "/book.bundle"), bn::core::StorageStatus::kOk);
    draw();
    EXPECT_EQ(fixture.drawer.ReadStatus(), bn::epub::SegmentStatus::kOk) << "read " << after;
    EXPECT_EQ(fixture.panel.Glyphs().size(), *glyphs) << "read " << after;
  }
  EXPECT_GE(failed, 2U);
}

TEST(PageDrawer, ReportsAPictureRecordThatTheCardFailsToReadWhereThePageEndsWithThePicture) {
  // A line of text, and a picture that fills the rest of the page, so that the
  // drawer reads nothing after the picture's record.
  bn::epub::BundleFile picture;
  picture.kind = std::to_underlying(bn::epub::MediaType::kPng);
  int after = 0;
  for (; after < 100; ++after) {
    Fixture fixture;
    BookChapter chapter;
    chapter.blocks.push_back(BookParagraph("abcd"));
    chapter.blocks.push_back(bn::test::BookPictureBlock(0, 40, 560));
    for (int more = 0; more < 4; ++more) {
      chapter.blocks.push_back(BookParagraph(Words(1000)));
    }
    fixture.pictureFiles = {picture};
    fixture.Open({chapter}, 700);
    ASSERT_FALSE(fixture.lines.empty());
    ASSERT_EQ(fixture.lines.back().block, 1U);
    fixture.Begin();
    fixture.storage.failReadAfter = after;
    for (int steps = 0; steps < 100000 && !fixture.drawer.Step(); ++steps) {
    }
    if (fixture.storage.readsFailed == 0) {
      EXPECT_EQ(fixture.drawer.ReadStatus(), bn::epub::SegmentStatus::kOk);
      break;  // Drawing the page makes no more reads than `after`.
    }
    EXPECT_EQ(fixture.drawer.ReadStatus(), bn::epub::SegmentStatus::kStoreFailed) << "read " << after;
  }
  EXPECT_GE(after, 2);
}

TEST(PageDrawer, ReachesTheEndOfATableRowWhoseEarlierCellEndsLowerOnThePage) {
  // A row of two cells side by side: twenty words in the first, which take
  // several lines, and one in the second, which ends higher on the page and
  // later in the chapter.
  const auto cell = [](std::uint16_t column) {
    bn::epub::BlockStyle style;
    style.has =
        static_cast<std::uint16_t>(std::uint32_t{bn::epub::kBlockTable} | std::uint32_t{bn::epub::kBlockTableStart});
    style.column = column;
    style.rowSpan = 1;
    style.columnSpan = 1;
    style.tableDepth = 1;
    style.rowStart = column;
    style.tableStart = column;
    return style;
  };
  Fixture fixture;
  BookChapter chapter;
  chapter.blocks.push_back(BookParagraph(Words(20), cell(0)));
  chapter.blocks.push_back(BookParagraph("abcd", cell(1)));
  fixture.Open({chapter}, 700);
  ASSERT_EQ(fixture.pager.RowsSideBySide(), 1U);
  ASSERT_FALSE(fixture.lines.empty());
  const auto lowest = std::ranges::max_element(fixture.lines, {}, &ChapterLine::top);
  ASSERT_EQ(lowest->block, 0U);

  fixture.Begin();
  while (!fixture.drawer.Step()) {
  }
  EXPECT_EQ(fixture.drawer.Through(), Words(20).size() + 4);
}

}  // namespace
