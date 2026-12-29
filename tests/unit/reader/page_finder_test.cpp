#include "reader/page_finder.h"

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "bundle_builder.h"
#include "clock_fakes.h"
#include "core/block_file.h"
#include "core/byte_map.h"
#include "core/storage.h"
#include "core/trace_stream.h"
#include "display_fakes.h"
#include "draw/font.h"
#include "epub/bundle.h"
#include "epub/import_reason.h"
#include "epub/place_file.h"
#include "font_image.h"
#include "hw/plane_panel.h"
#include "layout/chapter_lines.h"
#include "layout/face_measure.h"
#include "layout/face_setting.h"
#include "reader/book_shelf.h"
#include "reader/page_count.h"
#include "reader/page_pictures.h"
#include "reader/page_preparation.h"
#include "storage_fakes.h"
#include "stream_fakes.h"
#include "trace_fakes.h"
#include "ui/glyph_panel.h"

namespace {

using bn::layout::ChapterLine;
using bn::layout::ChapterPlace;
using bn::reader::PageFinder;
using bn::test::BookChapter;
using bn::test::BookParagraph;
using bn::test::SteppingClock;
using Found = PageFinder::Found;
using Entry = PageFinder::Entry;

// A serif face at `size`, whose letters a to z each advance the pen 10 pixels
// and whose lines are 24 pixels high.
bn::test::ImageFace SerifFace(std::uint16_t size) {
  bn::test::ImageFace face = bn::test::EmptyFace(0, 0, size);
  face.ascent = 16;
  face.descent = 5;
  face.lineHeight = 24;
  for (std::uint32_t letter = 'a'; letter <= 'z'; ++letter) {
    face.glyphs[letter] = bn::test::Block(40, 8, 10, 3);
  }
  face.glyphs[' '] = bn::test::Blank(20);
  return face;
}

// A serif face at size 20, on a page 400 pixels wide and five lines high. The
// fixture writes a book onto a card, opens it, and runs the finder over it.
struct Fixture {
  explicit Fixture(std::span<const std::uint8_t> families = {}) : setting(fonts, measure, families) {
    image = bn::test::FontImageBytes({SerifFace(20)});
    EXPECT_EQ(fonts.Open(std::span<const std::uint8_t>(image)), bn::draw::FontStatus::kOk);
    choices.size = 20;
    choices.pageWidth = 400;
    choices.pageHeight = 120;
    EXPECT_TRUE(setting.Choose(choices));
    EXPECT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
    EXPECT_TRUE(finder.Start({}));
  }

  void Open(const std::vector<BookChapter>& chapters) {
    ASSERT_TRUE(bn::test::WriteBundle(storage, "/book.bundle", chapters));
    ASSERT_EQ(file.Open(storage, "/book.bundle", bn::core::OpenMode::kRead), bn::core::StorageStatus::kOk);
    ASSERT_EQ(bundle.Open(file), bn::epub::BundleStatus::kOk);
    finder.Book(bundle, file, {});
  }

  // Steps the finder until it has found a page, or found that there is none.
  Found Look() {
    Found found = finder.SeekStep();
    for (int step = 0; step < 100000; ++step) {
      if (found == Found::kSeeking) {
        found = finder.SeekStep();
      } else if (found == Found::kPaging) {
        while (finder.PageStep()) {
        }
        found = finder.PagingDone();
      } else {
        return found;
      }
    }
    ADD_FAILURE() << "the search never finished";
    return found;
  }

  std::vector<std::uint8_t> image;
  bn::draw::FontImage fonts;
  bn::layout::FaceMeasure measure;
  bn::layout::FaceSetting setting;
  bn::layout::ReadingChoices choices;
  bn::test::TraceFixture<64> trace;
  bn::test::FakeSink sink;
  bn::core::TraceStream stream{trace.tracer, sink};
  bn::test::FakeStorage storage;
  SteppingClock clock;
  alignas(4) std::array<std::uint8_t, 4096> fileBuffer{};
  bn::core::BlockFile file{fileBuffer};
  alignas(4) std::array<std::uint8_t, bn::epub::kBundlePageBytes> bundlePage{};
  bn::epub::Bundle bundle{bundlePage};
  PageFinder finder{clock, stream, fonts, measure, setting, choices, "en"};
};

// A chapter of `count` paragraphs of one line each.
BookChapter Paragraphs(std::size_t count) {
  BookChapter chapter;
  for (std::size_t i = 0; i < count; ++i) {
    chapter.blocks.push_back(BookParagraph("abcd abcd"));
  }
  return chapter;
}

BookChapter NotImported() {
  BookChapter chapter;
  chapter.imported = false;
  return chapter;
}

// The first `count` paragraphs of a chapter, of which the importer has imported
// no more.
BookChapter Started(std::size_t count) {
  BookChapter chapter = Paragraphs(count);
  chapter.state = bn::epub::ChapterState::kStarted;
  return chapter;
}

// A chapter that was imported and has nothing in it.
BookChapter Empty() { return {}; }

// A chapter that the importer refused because it ran out of memory.
BookChapter Refused() {
  BookChapter chapter;
  chapter.state = bn::epub::ChapterState::kRefused;
  chapter.reason = static_cast<std::uint8_t>(bn::epub::ImportReason::kNoMemory);
  return chapter;
}

// A chapter of `count` paragraphs of one line each, with the id `id` at the
// start of paragraph `block`.
BookChapter WithId(std::size_t count, std::size_t block, const std::string& id) {
  BookChapter chapter = Paragraphs(count);
  std::vector<bn::test::BookPiece>& pieces = chapter.blocks[block].pieces;
  pieces.insert(pieces.begin(), bn::test::BookAnchor(id));
  return chapter;
}

// The goal of an entry of a table of contents that points to an id in chapter
// `chapter`.
PageFinder::Goal AtAnId(std::size_t chapter) {
  return {.chapter = chapter, .entry = Entry::kAbout, .place = {}, .direction = 1};
}

std::vector<ChapterLine> Copy(std::span<const ChapterLine> lines) { return {lines.begin(), lines.end()}; }

void ExpectSameLines(const std::vector<ChapterLine>& got, const std::vector<ChapterLine>& want) {
  ASSERT_EQ(got.size(), want.size());
  for (std::size_t i = 0; i < got.size(); ++i) {
    EXPECT_EQ(got[i].block, want[i].block) << "line " << i;
    EXPECT_EQ(got[i].begin, want[i].begin) << "line " << i;
    EXPECT_EQ(got[i].end, want[i].end) << "line " << i;
    EXPECT_EQ(got[i].top, want[i].top) << "line " << i;
    EXPECT_EQ(got[i].width, want[i].width) << "line " << i;
  }
}

TEST(PageFinder, DoesNotReuseTheImagesCountWithASeparateFamilyTable) {
  constexpr std::array<std::uint8_t, 1> kFamilies{0};
  Fixture fixture(kFamilies);
  fixture.fonts.Close();
  fixture.image = bn::test::WithLines(fixture.image, {}, 0);
  ASSERT_EQ(fixture.fonts.Open(fixture.image), bn::draw::FontStatus::kOk);
  ASSERT_TRUE(fixture.fonts.LayoutChecksum());
  ASSERT_TRUE(fixture.setting.Choose(fixture.choices));
  fixture.Open({Paragraphs(3)});
  fixture.finder.Go({.chapter = 0, .entry = Entry::kStart, .place = {}, .direction = 1});
  ASSERT_EQ(fixture.Look(), Found::kPage);
  EXPECT_FALSE(fixture.finder.CountKey(0));
}

TEST(PageFinder, CountKeyNeedsAFontChecksumAndTheOpenChapter) {
  Fixture fixture;
  fixture.Open({Paragraphs(3), Paragraphs(3)});
  fixture.finder.Go({.chapter = 0, .entry = Entry::kStart, .place = {}, .direction = 1});
  ASSERT_EQ(fixture.Look(), Found::kPage);
  EXPECT_FALSE(fixture.finder.CountKey(0));
  fixture.finder.Close();
  fixture.fonts.Close();
  fixture.image = bn::test::WithLines(fixture.image, {}, 0);
  ASSERT_EQ(fixture.fonts.Open(fixture.image), bn::draw::FontStatus::kOk);
  ASSERT_TRUE(fixture.setting.Choose(fixture.choices));
  fixture.finder.Book(fixture.bundle, fixture.file, {});
  EXPECT_FALSE(fixture.finder.CountKey(0));
  fixture.finder.Go({.chapter = 0, .entry = Entry::kStart, .place = {}, .direction = 1});
  ASSERT_EQ(fixture.Look(), Found::kPage);
  const auto reads = fixture.storage.reads.size();
  const auto key = fixture.finder.CountKey(0);
  ASSERT_TRUE(key);
  EXPECT_FALSE(fixture.finder.CountKey(1));
  // This image has just one size, so the same step serves both requests.
  fixture.choices.size = 21;
  ASSERT_TRUE(fixture.setting.Choose(fixture.choices));
  EXPECT_EQ(fixture.finder.CountKey(0), key);
  fixture.choices.pageHeight -= 1;
  ASSERT_TRUE(fixture.setting.Choose(fixture.choices));
  EXPECT_NE(fixture.finder.CountKey(0), key);
  fixture.choices.pageHeight += 1;
  ASSERT_TRUE(fixture.setting.Choose(fixture.choices));
  EXPECT_EQ(fixture.finder.CountKey(0), key);
  EXPECT_EQ(fixture.storage.reads.size(), reads);

  // Even with identical paragraphs the two chapters have distinct keys.
  fixture.finder.Go({.chapter = 1, .entry = Entry::kStart, .place = {}, .direction = 1});
  ASSERT_EQ(fixture.Look(), Found::kPage);
  EXPECT_FALSE(fixture.finder.CountKey(0));
  ASSERT_TRUE(fixture.finder.CountKey(1));
  EXPECT_NE(fixture.finder.CountKey(1), key);
  fixture.finder.Go({.chapter = 0, .entry = Entry::kStart, .place = {}, .direction = 1});
  ASSERT_EQ(fixture.Look(), Found::kPage);
  EXPECT_EQ(fixture.finder.CountKey(0), key);
  fixture.finder.Close();
  EXPECT_FALSE(fixture.finder.CountKey(0));
}

TEST(PageFinder, SkipsAChapterWithNothingInIt) {
  Fixture fixture;
  fixture.Open({Empty(), Paragraphs(3)});

  fixture.finder.Go({.chapter = 0, .entry = Entry::kStart, .place = {}, .direction = 1});
  ASSERT_EQ(fixture.Look(), Found::kPage);
  EXPECT_EQ(fixture.finder.Chapter(), 1U);
  EXPECT_EQ(fixture.finder.Page().first, ChapterPlace{});
  EXPECT_EQ(fixture.finder.Lines().size(), 3U);
}

TEST(PageFinder, ReportsAChapterThatIsNotImportedAndFindsItsPageOnceItIs) {
  Fixture fixture;
  fixture.Open({Paragraphs(3), NotImported(), Paragraphs(3)});

  // The finder does not skip this chapter when it arrives from the one before.
  fixture.finder.Go({.chapter = 1, .entry = Entry::kStart, .place = {}, .direction = 1});
  ASSERT_EQ(fixture.Look(), Found::kNotImported);
  EXPECT_EQ(fixture.finder.Wanted().chapter, 1U);
  EXPECT_EQ(fixture.finder.Wanted().entry, Entry::kStart);

  // Once the chapter is imported and the book is opened again, the finder looks
  // for the same page.
  fixture.file.Close();
  fixture.Open({Paragraphs(3), Paragraphs(2), Paragraphs(3)});
  fixture.finder.Again();
  ASSERT_EQ(fixture.Look(), Found::kPage);
  EXPECT_EQ(fixture.finder.Chapter(), 1U);
  EXPECT_EQ(fixture.finder.Lines().size(), 2U);
}

TEST(PageFinder, ShowsAPageOfAChaptersStartOnlyWhereTheStartGoesOnPastIt) {
  // Five lines to a page: the start has a page and two lines.
  Fixture fixture;
  fixture.Open({Started(7), Paragraphs(3)});
  fixture.finder.Go({.chapter = 0, .entry = Entry::kStart, .place = {}, .direction = 1});
  ASSERT_EQ(fixture.Look(), Found::kPage);
  EXPECT_TRUE(fixture.finder.HasStart(0));
  const std::vector<ChapterLine> first = Copy(fixture.finder.Lines());
  const ChapterPlace next = fixture.finder.Page().next;
  EXPECT_EQ(next, (ChapterPlace{.block = 5, .into = 0}));
  // It has no count of pages, and nothing after it is laid out ahead, not even
  // the next chapter's first page.
  EXPECT_FALSE(fixture.finder.CanCount(0));
  EXPECT_FALSE(fixture.finder.CountKey(0));
  fixture.finder.AheadStep(0, next, UINT64_MAX);
  EXPECT_FALSE(fixture.finder.AheadSet(0, next));
  EXPECT_FALSE(fixture.finder.CanFindNext(0));

  // The page after it needs all of the chapter.
  fixture.finder.Go({.chapter = 0, .entry = Entry::kDown, .place = next, .direction = 1});
  ASSERT_EQ(fixture.Look(), Found::kNotImported);
  EXPECT_EQ(fixture.finder.Wanted().chapter, 0U);
  EXPECT_EQ(fixture.finder.Wanted().place, next);
  EXPECT_EQ(fixture.finder.StartWanted().characters, 0U);
  fixture.file.Close();
  fixture.Open({Paragraphs(12), Paragraphs(3)});
  fixture.finder.Again();
  ASSERT_EQ(fixture.Look(), Found::kPage);
  EXPECT_FALSE(fixture.finder.HasStart(0));
  EXPECT_EQ(fixture.finder.Page().first, next);
  EXPECT_EQ(fixture.finder.Lines().size(), 5U);
  // The first page of the whole chapter is the one that its start gave.
  fixture.finder.Go({.chapter = 0, .entry = Entry::kStart, .place = {}, .direction = 1});
  ASSERT_EQ(fixture.Look(), Found::kPage);
  ExpectSameLines(Copy(fixture.finder.Lines()), first);
}

TEST(PageFinder, LaysOutAheadThePagesThatEndBeforeAChaptersStartDoes) {
  Fixture fixture;
  fixture.Open({Started(11)});
  fixture.finder.Go({.chapter = 0, .entry = Entry::kStart, .place = {}, .direction = 1});
  ASSERT_EQ(fixture.Look(), Found::kPage);
  const ChapterPlace second = fixture.finder.Page().next;
  fixture.finder.AheadStep(0, second, UINT64_MAX);
  EXPECT_TRUE(fixture.finder.AheadSet(0, second));
}

TEST(PageFinder, CountsNoPagesOfAChaptersStart) {
  for (const bool started : {false, true}) {
    Fixture fixture;
    fixture.fonts.Close();
    fixture.image = bn::test::WithLines(fixture.image, {}, 0);
    ASSERT_EQ(fixture.fonts.Open(fixture.image), bn::draw::FontStatus::kOk);
    ASSERT_TRUE(fixture.setting.Choose(fixture.choices));
    fixture.Open({started ? Started(11) : Paragraphs(11)});
    fixture.finder.Go({.chapter = 0, .entry = Entry::kStart, .place = {}, .direction = 1});
    ASSERT_EQ(fixture.Look(), Found::kPage);
    fixture.finder.AheadStep(0, fixture.finder.Page().next, UINT64_MAX);
    fixture.finder.CopyAhead();
    EXPECT_EQ(fixture.finder.CanCount(0), !started);
    EXPECT_EQ(fixture.finder.CountKey(0).has_value(), !started);
  }
}

TEST(PageFinder, NeedsAllOfAChapterForAPlaceWhereItsStartEnds) {
  Fixture fixture;
  fixture.Open({Started(20), Paragraphs(3)});
  fixture.finder.Go({.chapter = 0, .entry = Entry::kDown, .place = {.block = 20, .into = 0}, .direction = 1});
  ASSERT_EQ(fixture.Look(), Found::kNotImported);
  EXPECT_EQ(fixture.finder.Wanted().chapter, 0U);
  EXPECT_EQ(fixture.finder.StartWanted().characters, 0U);
}

TEST(PageFinder, AsksForTheStartOfAnotherChapterAfterItNeededAllOfOne) {
  Fixture fixture;
  fixture.Open({Started(7), NotImported()});
  const PageFinder::Goal pastStart{
      .chapter = 0, .entry = Entry::kDown, .place = {.block = 7, .into = 0}, .direction = 1};
  fixture.finder.Go(pastStart);
  ASSERT_EQ(fixture.Look(), Found::kNotImported);
  ASSERT_EQ(fixture.finder.StartWanted().characters, 0U);
  // The caller looks for another page.
  fixture.finder.Go({.chapter = 1, .entry = Entry::kStart, .place = {}, .direction = 1});
  ASSERT_EQ(fixture.Look(), Found::kNotImported);
  EXPECT_GE(fixture.finder.StartWanted().characters, PageFinder::kStartCharacters);
  // The finder itself goes on to the next chapter: once all of the first is
  // imported, it turns out to have no more than its start had.
  fixture.finder.Go(pastStart);
  ASSERT_EQ(fixture.Look(), Found::kNotImported);
  fixture.file.Close();
  fixture.Open({Paragraphs(7), NotImported()});
  fixture.finder.Again();
  ASSERT_EQ(fixture.Look(), Found::kNotImported);
  EXPECT_EQ(fixture.finder.Wanted().chapter, 1U);
  EXPECT_GE(fixture.finder.StartWanted().characters, PageFinder::kStartCharacters);
}

TEST(PageFinder, NeedsAllOfAChapterThatItEntersAtItsEnd) {
  Fixture fixture;
  fixture.Open({Started(20), Paragraphs(3)});
  fixture.finder.Go({.chapter = 0, .entry = Entry::kEnd, .place = {}, .direction = -1});
  ASSERT_EQ(fixture.Look(), Found::kNotImported);
  EXPECT_EQ(fixture.finder.StartWanted().characters, 0U);
  // Up from the next chapter's first page.
  fixture.finder.Go({.chapter = 1, .entry = Entry::kUp, .place = {}, .direction = -1});
  ASSERT_EQ(fixture.Look(), Found::kNotImported);
  EXPECT_EQ(fixture.finder.Wanted().chapter, 0U);
  EXPECT_EQ(fixture.finder.StartWanted().characters, 0U);
  // One of which nothing is imported.
  fixture.file.Close();
  fixture.Open({NotImported(), Paragraphs(3)});
  fixture.finder.Go({.chapter = 0, .entry = Entry::kEnd, .place = {}, .direction = -1});
  ASSERT_EQ(fixture.Look(), Found::kNotImported);
  EXPECT_EQ(fixture.finder.StartWanted().characters, 0U);
}

TEST(PageFinder, AsksForTheStartOfAChapterForItsFirstPageOrAnIdAndForAllOfItOtherwise) {
  Fixture fixture;
  fixture.Open({Paragraphs(3), NotImported(), NotImported()});
  // Until the class of the body's font is settled, enough of the chapter to
  // settle it.
  constexpr std::uint32_t kUnsettled = PageFinder::kStartCharacters + std::uint32_t{bn::layout::kBodyClassCharacters};
  // From the page before, over a chapter boundary.
  fixture.finder.Go({.chapter = 0, .entry = Entry::kDown, .place = {.block = 3, .into = 0}, .direction = 1});
  ASSERT_EQ(fixture.Look(), Found::kNotImported);
  EXPECT_EQ(fixture.finder.Wanted().chapter, 1U);
  EXPECT_EQ(fixture.finder.StartWanted().characters, kUnsettled);
  EXPECT_EQ(fixture.finder.StartWanted().id, "");
  fixture.finder.Go(AtAnId(1), "part");
  ASSERT_EQ(fixture.Look(), Found::kNotImported);
  EXPECT_EQ(fixture.finder.StartWanted().characters, kUnsettled);
  EXPECT_EQ(fixture.finder.StartWanted().id, "part");
  // A place inside it, and the place where a book was left.
  fixture.finder.Go({.chapter = 1, .entry = Entry::kDown, .place = {.block = 8, .into = 0}, .direction = 1});
  ASSERT_EQ(fixture.Look(), Found::kNotImported);
  EXPECT_EQ(fixture.finder.StartWanted().characters, 0U);
  bn::epub::SavedPlace place;
  bn::epub::PlaceTheBook(fixture.bundle.Book(), place);
  place.chapter = 1;
  fixture.finder.GoWhereLeft(place);
  ASSERT_EQ(fixture.Look(), Found::kNotImported);
  EXPECT_EQ(fixture.finder.StartWanted().characters, 0U);

  // With the class settled, enough for the page.
  fixture.file.Close();
  BookChapter settled;
  for (std::size_t i = 0; i < 2; ++i) {
    settled.blocks.push_back(BookParagraph(std::string(bn::layout::kBodyClassCharacters / 2, 'a')));
  }
  fixture.Open({settled, NotImported()});
  fixture.finder.Go({.chapter = 1, .entry = Entry::kStart, .place = {}, .direction = 1});
  ASSERT_EQ(fixture.Look(), Found::kNotImported);
  EXPECT_EQ(fixture.finder.StartWanted().characters, PageFinder::kStartCharacters);
}

TEST(PageFinder, FindsAnIdInAChaptersStartAndNeedsAllOfTheChapterForAnyOther) {
  Fixture fixture;
  BookChapter chapter = WithId(20, 6, "in");
  chapter.state = bn::epub::ChapterState::kStarted;
  chapter.idsAtEnd = {"end"};
  fixture.Open({chapter});
  fixture.finder.Go(AtAnId(0), "in");
  ASSERT_EQ(fixture.Look(), Found::kPage);
  EXPECT_EQ(fixture.finder.Page().first, (ChapterPlace{.block = 6, .into = 0}));
  // An id after the start, and one where the start ends.
  for (const char* const id : {"after", "end"}) {
    fixture.finder.Go(AtAnId(0), id);
    ASSERT_EQ(fixture.Look(), Found::kNotImported) << id;
    EXPECT_EQ(fixture.finder.StartWanted().characters, 0U) << id;
  }
  // The finder still looks for the id once the chapter is imported.
  fixture.file.Close();
  BookChapter whole = WithId(40, 20, "end");
  fixture.Open({whole});
  fixture.finder.Again();
  ASSERT_EQ(fixture.Look(), Found::kPage);
  EXPECT_EQ(fixture.finder.Page().first, (ChapterPlace{.block = 20, .into = 0}));
}

TEST(PageFinder, OpensABookInTheStartOfAChapterOnlyWhereItWasLeftInIt) {
  for (const std::uint32_t block : {std::uint32_t{5}, std::uint32_t{20}, std::uint32_t{25}}) {
    Fixture fixture;
    fixture.Open({Started(20)});
    bn::epub::SavedPlace place;
    bn::epub::PlaceTheBook(fixture.bundle.Book(), place);
    place.block = block;
    fixture.finder.GoWhereLeft(place);
    if (block < 20) {
      ASSERT_EQ(fixture.Look(), Found::kPage);
      EXPECT_EQ(fixture.finder.Page().first, (ChapterPlace{.block = block, .into = 0}));
      continue;
    }
    ASSERT_EQ(fixture.Look(), Found::kNotImported) << block;
    EXPECT_EQ(fixture.finder.StartWanted().characters, 0U);
    // The place stays the one that the book was left at.
    fixture.file.Close();
    fixture.Open({Paragraphs(40)});
    fixture.finder.Again();
    ASSERT_EQ(fixture.Look(), Found::kPage);
    EXPECT_EQ(fixture.finder.Page().first, (ChapterPlace{.block = block, .into = 0}));
  }
}

TEST(PageFinder, NeedsAllOfAChapterForAPlaceThatWasLeftUnderOtherTextRules) {
  // The finder finds such a place by where its block began in the document,
  // which may be after the start. Paragraph 0 begins at byte 100, and each other
  // 100 bytes after the one before it.
  Fixture fixture;
  fixture.Open({Started(20)});
  bn::epub::SavedPlace place;
  bn::epub::PlaceTheBook(fixture.bundle.Book(), place);
  place.textRules = static_cast<std::uint16_t>(place.textRules + 1);
  place.block = 12;
  place.source = 2500;
  fixture.finder.GoWhereLeft(place);
  ASSERT_EQ(fixture.Look(), Found::kNotImported);
  EXPECT_EQ(fixture.finder.StartWanted().characters, 0U);
  fixture.file.Close();
  fixture.Open({Paragraphs(40)});
  fixture.finder.Again();
  ASSERT_EQ(fixture.Look(), Found::kPage);
  EXPECT_EQ(fixture.finder.Page().first.block, 24U);
}

TEST(PageFinder, FindsThePageWhereABookWasLeftOnceItsChapterIsImported) {
  Fixture fixture;
  fixture.Open({Paragraphs(3), NotImported()});
  bn::epub::SavedPlace place;
  bn::epub::PlaceTheBook(fixture.bundle.Book(), place);
  place.chapter = 1;
  place.block = 7;
  place.into = 0;

  fixture.finder.GoWhereLeft(place);
  ASSERT_EQ(fixture.Look(), Found::kNotImported);
  EXPECT_EQ(fixture.finder.Wanted().chapter, 1U);
  fixture.file.Close();
  fixture.Open({Paragraphs(3), Paragraphs(12)});
  fixture.finder.Again();
  ASSERT_EQ(fixture.Look(), Found::kPage);
  EXPECT_EQ(fixture.finder.Chapter(), 1U);
  EXPECT_EQ(fixture.finder.Page().first, (ChapterPlace{.block = 7, .into = 0}));
}

TEST(PageFinder, FindsThePageAboutAnIdInItsChapter) {
  Fixture fixture;
  fixture.Open({Paragraphs(3), WithId(40, 23, "there"), Paragraphs(3)});
  fixture.finder.Go(AtAnId(1), "there");
  ASSERT_EQ(fixture.Look(), Found::kPage);
  EXPECT_EQ(fixture.finder.Chapter(), 1U);
  EXPECT_EQ(fixture.finder.Page().first, (ChapterPlace{.block = 23, .into = 0}));
  // The goal has the place found.
  EXPECT_EQ(fixture.finder.Wanted().place, (ChapterPlace{.block = 23, .into = 0}));
  // A search without an id does not look for that one.
  fixture.finder.Go(AtAnId(1));
  ASSERT_EQ(fixture.Look(), Found::kPage);
  EXPECT_EQ(fixture.finder.Page().first, ChapterPlace{});
}

TEST(PageFinder, StartsTheChapterWhereItDoesNotHaveTheId) {
  Fixture fixture;
  fixture.Open({Paragraphs(3), WithId(40, 23, "there"), Paragraphs(3)});
  fixture.finder.Go(AtAnId(1), "elsewhere");
  ASSERT_EQ(fixture.Look(), Found::kPage);
  EXPECT_EQ(fixture.finder.Chapter(), 1U);
  EXPECT_EQ(fixture.finder.Page().first, ChapterPlace{});
}

TEST(PageFinder, FindsThePageAboutAnIdOnceItsChapterIsImported) {
  Fixture fixture;
  fixture.Open({Paragraphs(3), NotImported()});
  {
    // The finder keeps its own copy of the id.
    std::string id = "there";
    fixture.finder.Go(AtAnId(1), id);
    id = "gone!";
  }
  ASSERT_EQ(fixture.Look(), Found::kNotImported);
  fixture.file.Close();
  fixture.Open({Paragraphs(3), WithId(40, 23, "there")});
  fixture.finder.Again();
  ASSERT_EQ(fixture.Look(), Found::kPage);
  EXPECT_EQ(fixture.finder.Chapter(), 1U);
  EXPECT_EQ(fixture.finder.Page().first, (ChapterPlace{.block = 23, .into = 0}));
}

TEST(PageFinder, FindsTheChaptersLastPageForAnIdAfterAllOfItsText) {
  BookChapter chapter = Paragraphs(12);
  chapter.idsAtEnd.emplace_back("end");
  Fixture fixture;
  fixture.Open({Paragraphs(3), chapter, Paragraphs(3)});
  fixture.finder.Go(AtAnId(1), "end");
  ASSERT_EQ(fixture.Look(), Found::kPage);
  EXPECT_EQ(fixture.finder.Chapter(), 1U);
  EXPECT_EQ(fixture.finder.Page().next, fixture.finder.End());
  EXPECT_NE(fixture.finder.Page().first, ChapterPlace{});
}

TEST(PageFinder, LooksForNoIdInTheChapterAfterOneWithNothingInIt) {
  Fixture fixture;
  fixture.Open({Paragraphs(3), Empty(), WithId(40, 23, "there")});
  fixture.finder.Go(AtAnId(1), "there");
  ASSERT_EQ(fixture.Look(), Found::kPage);
  EXPECT_EQ(fixture.finder.Chapter(), 2U);
  EXPECT_EQ(fixture.finder.Page().first, ChapterPlace{});
  EXPECT_EQ(fixture.finder.Wanted().place, ChapterPlace{});
}

TEST(PageFinder, ReportsWhenThereIsNoFurtherChapterInTheDirectionOfTheSearch) {
  Fixture fixture;
  fixture.Open({Paragraphs(3), Empty()});

  fixture.finder.Go({.chapter = 1, .entry = Entry::kStart, .place = {}, .direction = 1});
  EXPECT_EQ(fixture.Look(), Found::kNoChapter);
  // The chapter before the first one, as the viewer requests it: one less than
  // chapter 0.
  fixture.finder.Go({.chapter = SIZE_MAX, .entry = Entry::kEnd, .place = {}, .direction = -1});
  EXPECT_EQ(fixture.Look(), Found::kNoChapter);
  EXPECT_EQ(fixture.finder.Wanted().direction, -1);
}

TEST(PageFinder, ReportsWhenItCannotLayOutThePageOfAGoalWithNoDirection) {
  Fixture fixture;
  fixture.Open({Empty(), Paragraphs(3)});

  fixture.finder.Go({.chapter = 0, .entry = Entry::kAbout, .place = {}, .direction = 0});
  EXPECT_EQ(fixture.Look(), Found::kNotAgain);
}

TEST(PageFinder, ReturnsARefusedChapterAsItsNote) {
  Fixture fixture;
  fixture.Open({Paragraphs(3), Refused(), Paragraphs(3)});

  // The finder enters it from the chapter before, and from the chapter after.
  fixture.finder.Go({.chapter = 1, .entry = Entry::kStart, .place = {}, .direction = 1});
  ASSERT_EQ(fixture.Look(), Found::kRefused);
  EXPECT_EQ(fixture.finder.Chapter(), 1U);
  EXPECT_EQ(fixture.finder.Record().state, bn::epub::ChapterState::kRefused);
  EXPECT_EQ(fixture.finder.Record().reason, static_cast<std::uint8_t>(bn::epub::ImportReason::kNoMemory));
  EXPECT_TRUE(fixture.finder.Lines().empty());
  fixture.finder.Go({.chapter = 1, .entry = Entry::kEnd, .place = {}, .direction = -1});
  EXPECT_EQ(fixture.Look(), Found::kRefused);
}

TEST(PageFinder, FindsTheNoteAfterTheLastPageOfAChapterThatWasCutShort) {
  Fixture fixture;
  BookChapter cut = Paragraphs(3);
  cut.state = bn::epub::ChapterState::kCutShort;
  fixture.Open({cut});

  // Its first page is its text.
  fixture.finder.Go({.chapter = 0, .entry = Entry::kStart, .place = {}, .direction = 1});
  ASSERT_EQ(fixture.Look(), Found::kPage);
  ASSERT_EQ(fixture.finder.Lines().size(), 3U);
  const ChapterPlace end = fixture.finder.Page().next;
  ASSERT_EQ(end, fixture.finder.End());
  // Down from its last line, and entering the chapter at its end, the finder
  // finds the note.
  fixture.finder.Go({.chapter = 0, .entry = Entry::kDown, .place = end, .direction = 1});
  ASSERT_EQ(fixture.Look(), Found::kCutShort);
  EXPECT_EQ(fixture.finder.OpenRecord().state, bn::epub::ChapterState::kCutShort);
  EXPECT_TRUE(fixture.finder.Lines().empty());
  fixture.finder.Go({.chapter = 0, .entry = Entry::kEnd, .place = {}, .direction = -1});
  EXPECT_EQ(fixture.Look(), Found::kCutShort);
}

TEST(PagePreparation, PausesCountingAtTheBudgetAndKeepsThePreparedLayout) {
  Fixture fixture;
  fixture.Open({Paragraphs(12)});
  fixture.finder.Go({.chapter = 0, .entry = Entry::kStart, .place = {}, .direction = 1});
  ASSERT_EQ(fixture.Look(), Found::kPage);
  const auto page = fixture.finder.Page();
  bn::reader::PagePreparation preparation(fixture.finder, fixture.setting, fixture.clock, fixture.stream,
                                          fixture.storage);
  EXPECT_FALSE(preparation.CanCount(0, page.next, 1));
  fixture.finder.AheadStep(0, page.next, UINT64_MAX);
  ASSERT_TRUE(preparation.NeedsDrawing(0, page.next));
  fixture.finder.CopyAhead();

  ASSERT_TRUE(preparation.CanCount(0, page.next, 1));
  preparation.CountStep(0, page, UINT64_MAX);
  EXPECT_FALSE(preparation.CanCount(0, page.next, 1));
  EXPECT_FALSE(preparation.NumberOf(0, fixture.finder.AheadPage()));
  preparation.PageShown();
  ASSERT_TRUE(preparation.CanCount(0, page.next, 1));
  for (int turn = 0; turn < 10 && preparation.CanCount(0, page.next, UINT64_MAX); ++turn) {
    preparation.CountStep(0, page, UINT64_MAX);
  }
  const auto number = preparation.NumberOf(0, fixture.finder.AheadPage()).value_or(bn::reader::PageCount::Number{});
  EXPECT_EQ(number.page, 2U);
  EXPECT_EQ(number.pages, 3U);
  EXPECT_TRUE(fixture.finder.CanTakeAhead({.chapter = 0, .entry = Entry::kDown, .place = page.next, .direction = 1}));
  preparation.ResetCount();
  EXPECT_FALSE(preparation.NumberOf(0, fixture.finder.AheadPage()));
}

TEST(PagePreparation, WaitsForNoCountToAlignAPageOfAChaptersStart) {
  for (const bool started : {false, true}) {
    Fixture fixture;
    fixture.Open({started ? Started(40) : Paragraphs(40)});
    fixture.finder.Go({.chapter = 0, .entry = Entry::kStart, .place = {}, .direction = 1});
    ASSERT_EQ(fixture.Look(), Found::kPage);
    bn::reader::PagePreparation preparation(fixture.finder, fixture.setting, fixture.clock, fixture.stream,
                                            fixture.storage);
    const bn::reader::BookShelf shelf(fixture.storage, fixture.clock, fixture.stream);
    preparation.BeginAligning();
    // The page shown, in another size.
    const auto aligning = preparation.AlignStep(
        shelf, {.chapter = 0, .entry = Entry::kAbout, .place = {.block = 7, .into = 0}, .direction = 0}, false, 0);
    EXPECT_EQ(aligning == bn::reader::PagePreparation::Aligning::kDone, started);
  }
}

TEST(PagePreparation, ReturnsACountedPageOnlyForARequestThatCouldBeginBetweenTwo) {
  // Pages counted from paragraphs 0, 5, 10 and 15.
  Fixture fixture;
  fixture.Open({Paragraphs(20), Paragraphs(20)});
  fixture.finder.Go({.chapter = 0, .entry = Entry::kStart, .place = {}, .direction = 1});
  ASSERT_EQ(fixture.Look(), Found::kPage);
  const bn::layout::ChapterPage page = fixture.finder.Page();
  bn::reader::PagePreparation preparation(fixture.finder, fixture.setting, fixture.clock, fixture.stream,
                                          fixture.storage);
  const auto counted = [&preparation](Entry entry, std::uint32_t block, int direction, bool left = false,
                                      std::size_t chapter = 0) -> std::optional<std::uint32_t> {
    const auto goal = preparation.CountedGoal(
        {.chapter = chapter, .entry = entry, .place = {.block = block}, .direction = direction}, left);
    if (!goal) {
      return std::nullopt;
    }
    EXPECT_EQ(goal->chapter, chapter);
    EXPECT_EQ(goal->entry, Entry::kDown);
    EXPECT_EQ(goal->direction, direction);
    return goal->place.block;
  };
  EXPECT_FALSE(counted(Entry::kUp, 12, -1)) << "before the count";
  for (int turn = 0; turn < 10 && !preparation.NumberOf(0, page); ++turn) {
    preparation.CountStep(0, page, UINT64_MAX);
  }
  ASSERT_TRUE(preparation.NumberOf(0, page));
  EXPECT_EQ(counted(Entry::kUp, 12, -1), 10U);
  EXPECT_EQ(counted(Entry::kUp, 10, -1), 5U);
  EXPECT_EQ(counted(Entry::kEnd, 0, -1), 15U);
  // A page laid out again, and the page of an entry of the contents, which
  // begins with its heading.
  EXPECT_EQ(counted(Entry::kAbout, 12, 0), 10U);
  EXPECT_FALSE(counted(Entry::kAbout, 12, 1));
  // A page down, and the page where a book was left.
  EXPECT_FALSE(counted(Entry::kDown, 12, 1));
  EXPECT_EQ(counted(Entry::kDown, 12, 1, true), 10U);
  EXPECT_FALSE(counted(Entry::kDown, 10, 1, true)) << "it begins there already";
  EXPECT_FALSE(counted(Entry::kStart, 0, 1));
  EXPECT_FALSE(counted(Entry::kUp, 12, -1, false, 1)) << "another chapter";
}

TEST(PagePreparation, KeepsTheFacesThatAPageDrawnAheadIsInUntilItsDrawingIsTaken) {
  // An image that can hold more faces than the finder keeps.
  std::vector<bn::test::ImageFace> faces;
  while (faces.size() <= PageFinder::kKeptFaces) {
    faces.push_back(SerifFace(static_cast<std::uint16_t>(20 + faces.size())));
  }
  const std::vector<std::uint8_t> image = bn::test::FontImageBytes(faces);
  bn::core::MemoryByteMap map(image);
  Fixture fixture;
  fixture.fonts.Close();
  ASSERT_EQ(fixture.fonts.Open(map), bn::draw::FontStatus::kOk);
  ASSERT_TRUE(fixture.setting.Choose(fixture.choices));
  const auto holdEveryFace = [&fixture] {
    for (std::size_t i = 0; i < fixture.fonts.Faces(); ++i) {
      bn::draw::Face face = fixture.fonts.FaceAt(i);
      EXPECT_TRUE(fixture.fonts.Hold(face));
    }
  };

  // The second of a chapter's four pages, and the page after it.
  fixture.Open({Paragraphs(20)});
  fixture.finder.Go({.chapter = 0, .entry = Entry::kDown, .place = {.block = 5, .into = 0}, .direction = 1});
  ASSERT_EQ(fixture.Look(), Found::kPage);
  const bn::layout::ChapterPage page = fixture.finder.Page();
  fixture.finder.AheadStep(0, page.next, UINT64_MAX);
  bn::reader::PagePreparation preparation(fixture.finder, fixture.setting, fixture.clock, fixture.stream,
                                          fixture.storage);
  ASSERT_TRUE(preparation.NeedsDrawing(0, page.next));

  // The viewer draws the page after, and that takes every face.
  bn::test::FakeDisplay display;
  bn::hw::PlanePanel planes{display, fixture.clock};
  bn::ui::GlyphPanel panel{planes, fixture.clock, fixture.fonts};
  bn::reader::PagePictures pictures{fixture.storage, fixture.clock, "/cache", 4, 400};
  ASSERT_TRUE(preparation.DrawStep(UINT64_MAX, pictures, panel, planes, [&holdEveryFace](bool) {
    holdEveryFace();
    return bn::reader::PagePreparation::Drawing::kDone;
  }));
  ASSERT_GT(fixture.fonts.Held(), PageFinder::kKeptFaces);
  const std::size_t held = fixture.fonts.Held();

  // The finder lays out neither the page before nor, once it has forgotten its
  // work, the page after again.
  const PageFinder::Goal up{.chapter = 0, .entry = Entry::kUp, .place = page.first, .direction = -1};
  ASSERT_TRUE(fixture.finder.CanSetBefore(up));
  fixture.finder.BeforeStep(up, UINT64_MAX);
  EXPECT_EQ(fixture.fonts.Held(), held);
  EXPECT_FALSE(fixture.finder.CanSetBefore(up));
  EXPECT_FALSE(fixture.finder.CanTakeAhead(up));
  fixture.finder.Forget();
  ASSERT_TRUE(fixture.finder.CanSetAhead(0));
  fixture.finder.AheadStep(0, page.next, UINT64_MAX);
  EXPECT_EQ(fixture.fonts.Held(), held);
  EXPECT_FALSE(fixture.finder.CanSetAhead(0));
  EXPECT_FALSE(fixture.finder.AheadSet(0, page.next));

  // Without the drawing, it releases them and lays out the page after.
  preparation.Discard();
  fixture.finder.Forget();
  fixture.finder.AheadStep(0, page.next, UINT64_MAX);
  EXPECT_LE(fixture.fonts.Held(), PageFinder::kKeptFaces);
  EXPECT_TRUE(fixture.finder.AheadSet(0, page.next));
}

TEST(PageFinder, TakesAPageLaidOutAheadThatMatchesTheOneLaidOutOnRequest) {
  Fixture fixture;
  fixture.Open({Paragraphs(12)});
  fixture.finder.Go({.chapter = 0, .entry = Entry::kStart, .place = {}, .direction = 1});
  ASSERT_EQ(fixture.Look(), Found::kPage);
  const ChapterPlace next = fixture.finder.Page().next;
  ASSERT_NE(next, ChapterPlace{});

  // The finder lays out the next page ahead from the end of the page shown, one
  // turn at a time.
  ASSERT_TRUE(fixture.finder.CanSetAhead(0));
  EXPECT_FALSE(fixture.finder.CanSetAhead(1));
  int turns = 0;
  do {
    fixture.finder.AheadStep(0, next, fixture.clock.now + 50);
    ++turns;
  } while (fixture.finder.SettingAhead() && turns < 10000);
  const PageFinder::Goal down{.chapter = 0, .entry = Entry::kDown, .place = next, .direction = 1};
  ASSERT_TRUE(fixture.finder.CanTakeAhead(down));
  EXPECT_FALSE(fixture.finder.CanTakeAhead({.chapter = 0, .entry = Entry::kDown, .place = {}, .direction = 1}));
  ASSERT_EQ(fixture.finder.TakeAhead(down), Found::kPage);
  EXPECT_TRUE(fixture.finder.CameAhead());
  const std::vector<ChapterLine> ahead = Copy(fixture.finder.Lines());
  const ChapterPlace aheadFirst = fixture.finder.Page().first;

  // The same page, laid out when the viewer requests it.
  fixture.finder.ForgetCameAhead();
  fixture.finder.Go(down);
  ASSERT_EQ(fixture.Look(), Found::kPage);
  EXPECT_FALSE(fixture.finder.CameAhead());
  EXPECT_EQ(fixture.finder.Page().first, aheadFirst);
  ExpectSameLines(ahead, Copy(fixture.finder.Lines()));
}

TEST(PageFinder, FindsAPageOfTheSameChapterWhereverItAbandonsAnotherSearch) {
  // A search for a page about a block, and one for an id, each abandoned after
  // every number of its steps for the first page of the same chapter.
  for (const std::string_view id : {"", "here"}) {
    Fixture fixture;
    fixture.Open({WithId(300, 250, "here"), Paragraphs(3)});
    const PageFinder::Goal start{.chapter = 0, .entry = Entry::kStart, .place = {}, .direction = 1};
    const PageFinder::Goal about{
        .chapter = 0, .entry = Entry::kAbout, .place = {.block = 280, .into = 0}, .direction = 0};
    bool over = false;
    std::size_t steps = 0;
    for (; !over && steps < 1000; ++steps) {
      // The chapter is open, and the pager keeps no block's location.
      fixture.finder.Go(start);
      ASSERT_EQ(fixture.Look(), Found::kPage);
      fixture.finder.Forget();
      fixture.finder.Go(about, id);
      Found found = Found::kSeeking;
      for (std::size_t step = 0; step < steps && !over; ++step) {
        if (found == Found::kSeeking) {
          found = fixture.finder.SeekStep();
        } else if (!fixture.finder.PageStep()) {
          over = true;
        }
      }
      fixture.finder.Go(start);
      ASSERT_EQ(fixture.Look(), Found::kPage) << id << " " << steps;
      EXPECT_EQ(fixture.finder.Chapter(), 0U) << id << " " << steps;
      EXPECT_EQ(fixture.finder.Page().first, ChapterPlace{}) << id << " " << steps;
    }
    EXPECT_GT(steps, 5U);
    EXPECT_TRUE(over);
  }
}

// Has the finder show the last page of chapter 0, whose end is `end`, and
// find out that the page after it is in another chapter.
void ShowLastPage(Fixture& fixture, ChapterPlace& end) {
  fixture.finder.Go({.chapter = 0, .entry = Entry::kStart, .place = {}, .direction = 1});
  ASSERT_EQ(fixture.Look(), Found::kPage);
  while (fixture.finder.Page().next != fixture.finder.End()) {
    fixture.finder.Go({.chapter = 0, .entry = Entry::kDown, .place = fixture.finder.Page().next, .direction = 1});
    ASSERT_EQ(fixture.Look(), Found::kPage);
  }
  end = fixture.finder.Page().next;
  ASSERT_EQ(end, fixture.finder.End());
  EXPECT_FALSE(fixture.finder.CanFindNext(0));
  ASSERT_TRUE(fixture.finder.CanSetAhead(0));
  fixture.finder.AheadStep(0, end, UINT64_MAX);
  EXPECT_FALSE(fixture.finder.CanSetAhead(0));
  EXPECT_FALSE(fixture.finder.AheadSet(0, end));
}

TEST(PageFinder, FindsTheFirstPageOfTheNextChapterAheadAndTakesItAtAnyStep) {
  // The next chapter with something in it is the third.
  const std::vector<BookChapter> book = {Paragraphs(7), Empty(), Paragraphs(12)};
  std::vector<ChapterLine> wanted;
  ChapterPlace wantedNext;
  {
    Fixture fixture;
    fixture.Open(book);
    ChapterPlace end;
    ShowLastPage(fixture, end);
    fixture.finder.Go({.chapter = 0, .entry = Entry::kDown, .place = end, .direction = 1});
    ASSERT_EQ(fixture.Look(), Found::kPage);
    ASSERT_EQ(fixture.finder.Chapter(), 2U);
    wanted = Copy(fixture.finder.Lines());
    wantedNext = fixture.finder.Page().next;
  }
  ASSERT_EQ(wanted.size(), 5U);
  bool sought = false;
  bool paged = false;
  bool whole = false;
  for (int steps = 1; !whole; ++steps) {
    ASSERT_LT(steps, 1000);
    Fixture fixture;
    fixture.Open(book);
    ChapterPlace end;
    ShowLastPage(fixture, end);
    const PageFinder::Goal down{.chapter = 0, .entry = Entry::kDown, .place = end, .direction = 1};
    EXPECT_FALSE(fixture.finder.CanTakeAhead(down));
    for (int step = 0; step < steps && fixture.finder.CanFindNext(0); ++step) {
      fixture.finder.NextChapterStep(0);
    }
    EXPECT_FALSE(fixture.finder.CanFindNext(1));
    EXPECT_FALSE(fixture.finder.CanTakeAhead({.chapter = 0, .entry = Entry::kUp, .place = end, .direction = -1}));
    EXPECT_FALSE(fixture.finder.CanTakeAhead({.chapter = 2, .entry = Entry::kDown, .place = end, .direction = 1}));
    if (fixture.finder.AheadSet(0, end)) {
      whole = true;
      EXPECT_EQ(fixture.finder.AheadChapter(), 2U);
      EXPECT_EQ(fixture.finder.AheadPage().first, ChapterPlace{});
      EXPECT_EQ(fixture.finder.AheadPage().next, wantedNext);
      ExpectSameLines(Copy(fixture.finder.Lines()), wanted);
      // That chapter is the open one: the finder does nothing more in the
      // chapter of the page shown.
      EXPECT_TRUE(fixture.finder.HasOpen(2));
      EXPECT_FALSE(fixture.finder.HasOpen(0));
      EXPECT_FALSE(fixture.finder.CanCount(0));
      EXPECT_FALSE(fixture.finder.CanSetBefore({.chapter = 0, .entry = Entry::kDown, .place = {}, .direction = -1}));
    }
    ASSERT_TRUE(fixture.finder.CanTakeAhead(down)) << steps;
    const Found taken = fixture.finder.TakeAhead(down);
    EXPECT_EQ(taken == Found::kPage, whole) << steps;
    sought = sought || taken == Found::kSeeking;
    paged = paged || taken == Found::kPaging;
    EXPECT_TRUE(fixture.finder.CameAhead());
    EXPECT_FALSE(fixture.finder.CanTakeAhead(down));
    // The search goes on from there, as one that began with the press would.
    Found found = taken;
    if (found == Found::kPaging) {
      while (fixture.finder.PageStep()) {
      }
      found = fixture.finder.PagingDone();
    }
    ASSERT_EQ(found == Found::kSeeking ? fixture.Look() : found, Found::kPage) << steps;
    EXPECT_EQ(fixture.finder.Chapter(), 2U);
    EXPECT_EQ(fixture.finder.Page().first, ChapterPlace{});
    EXPECT_EQ(fixture.finder.Page().next, wantedNext);
    ExpectSameLines(Copy(fixture.finder.Lines()), wanted);
    EXPECT_TRUE(fixture.finder.CanSetAhead(2));
  }
  EXPECT_TRUE(sought);
  EXPECT_TRUE(paged);
}

TEST(PageFinder, FindsAnyOtherPageAfterItHasLookedInTheNextChapterAhead) {
  const std::vector<BookChapter> book = {Paragraphs(7), Paragraphs(12)};
  for (int steps = 1; steps < 60; ++steps) {
    Fixture fixture;
    fixture.Open(book);
    ChapterPlace end;
    ShowLastPage(fixture, end);
    for (int step = 0; step < steps && fixture.finder.CanFindNext(0); ++step) {
      fixture.finder.NextChapterStep(0);
    }
    fixture.finder.Go({.chapter = 0, .entry = Entry::kStart, .place = {}, .direction = -1});
    ASSERT_EQ(fixture.Look(), Found::kPage) << steps;
    EXPECT_EQ(fixture.finder.Chapter(), 0U);
    EXPECT_EQ(fixture.finder.Page().first, ChapterPlace{});
    EXPECT_EQ(fixture.finder.Lines().size(), 5U);
    EXPECT_TRUE(fixture.finder.HasOpen(0));
    EXPECT_FALSE(fixture.finder.CanFindNext(0));
  }
}

TEST(PageFinder, LooksInTheNextChapterAheadOnceItIsImportedAndNeverForANote) {
  {
    // The finder can lay out the page before meanwhile: the chapter stays open.
    Fixture fixture;
    fixture.Open({Paragraphs(7), NotImported()});
    ChapterPlace end;
    ShowLastPage(fixture, end);
    ASSERT_TRUE(fixture.finder.CanFindNext(0));
    fixture.finder.NextChapterStep(UINT64_MAX);
    EXPECT_FALSE(fixture.finder.CanFindNext(0));
    EXPECT_FALSE(fixture.finder.AheadSet(0, end));
    EXPECT_TRUE(fixture.finder.HasOpen(0));
    EXPECT_TRUE(fixture.finder.CanCount(0));
    const PageFinder::Goal before{.chapter = 0, .entry = Entry::kDown, .place = {}, .direction = -1};
    ASSERT_TRUE(fixture.finder.CanSetBefore(before));
    fixture.finder.BeforeStep(before, UINT64_MAX);
    EXPECT_TRUE(fixture.finder.CanTakeAhead(before));

    ASSERT_TRUE(bn::test::WriteBundle(fixture.storage, "/imported.bundle", {Paragraphs(7), Paragraphs(3)}));
    fixture.bundle.Close();
    fixture.file.Close();
    ASSERT_EQ(fixture.file.Open(fixture.storage, "/imported.bundle", bn::core::OpenMode::kRead),
              bn::core::StorageStatus::kOk);
    ASSERT_EQ(fixture.bundle.Open(fixture.file), bn::epub::BundleStatus::kOk);
    fixture.finder.Book(fixture.bundle, fixture.file, {});
    ASSERT_TRUE(fixture.finder.CanFindNext(0));
    fixture.finder.NextChapterStep(UINT64_MAX);
    EXPECT_TRUE(fixture.finder.AheadSet(0, end));
    EXPECT_EQ(fixture.finder.AheadChapter(), 1U);
  }
  BookChapter cut = Paragraphs(7);
  cut.state = bn::epub::ChapterState::kCutShort;
  cut.reason = static_cast<std::uint8_t>(bn::epub::ImportReason::kNoMemory);
  struct Case {
    const char* name;
    std::vector<BookChapter> book;
    Found press;
  };
  for (const Case& c : {Case{.name = "cut short", .book = {cut, Paragraphs(3)}, .press = Found::kCutShort},
                        Case{.name = "refused", .book = {Paragraphs(7), Refused()}, .press = Found::kRefused},
                        Case{.name = "the end", .book = {Paragraphs(7)}, .press = Found::kNoChapter}}) {
    Fixture fixture;
    fixture.Open(c.book);
    ChapterPlace end;
    ShowLastPage(fixture, end);
    if (fixture.finder.CanFindNext(0)) {
      fixture.finder.NextChapterStep(UINT64_MAX);
    }
    EXPECT_FALSE(fixture.finder.CanFindNext(0)) << c.name;
    EXPECT_FALSE(fixture.finder.AheadSet(0, end)) << c.name;
    EXPECT_TRUE(fixture.finder.CanCount(0)) << c.name;
    const PageFinder::Goal down{.chapter = 0, .entry = Entry::kDown, .place = end, .direction = 1};
    EXPECT_FALSE(fixture.finder.CanTakeAhead(down)) << c.name;
    fixture.finder.Go(down);
    EXPECT_EQ(fixture.Look(), c.press) << c.name;
  }
}

TEST(PageFinder, DiscardsWhatItLaidOutAheadWhenHowPagesAreLaidOutChanges) {
  Fixture fixture;
  fixture.Open({Paragraphs(12)});
  fixture.finder.Go({.chapter = 0, .entry = Entry::kStart, .place = {}, .direction = 1});
  ASSERT_EQ(fixture.Look(), Found::kPage);
  const ChapterPlace next = fixture.finder.Page().next;
  fixture.finder.AheadStep(0, next, UINT64_MAX);
  const PageFinder::Goal down{.chapter = 0, .entry = Entry::kDown, .place = next, .direction = 1};
  ASSERT_TRUE(fixture.finder.CanTakeAhead(down));

  fixture.finder.Forget();
  EXPECT_FALSE(fixture.finder.CanTakeAhead(down));
  // The finder can lay it out ahead again.
  EXPECT_TRUE(fixture.finder.CanSetAhead(0));
}

TEST(PageFinder, AbandonsThePageItIsLayingOutAheadAsItLendsItsSetter) {
  Fixture fixture;
  fixture.Open({Paragraphs(12)});
  fixture.finder.Go({.chapter = 0, .entry = Entry::kStart, .place = {}, .direction = 1});
  ASSERT_EQ(fixture.Look(), Found::kPage);
  const ChapterPlace next = fixture.finder.Page().next;
  // A step of the page after, whose paragraph is then in the setter.
  fixture.finder.AheadStep(0, next, 0);
  ASSERT_TRUE(fixture.finder.SettingAhead());
  EXPECT_NE(fixture.finder.LendSetter(), nullptr);
  EXPECT_FALSE(fixture.finder.SettingAhead());
  // It lays the page out anew, from its start.
  const PageFinder::Goal down{.chapter = 0, .entry = Entry::kDown, .place = next, .direction = 1};
  EXPECT_TRUE(fixture.finder.CanSetAhead(0));
  fixture.finder.AheadStep(0, next, UINT64_MAX);
  EXPECT_TRUE(fixture.finder.CanTakeAhead(down));
  // With its memory freed, it has none to lend.
  fixture.finder.Stop();
  EXPECT_EQ(fixture.finder.LendSetter(), nullptr);
}

TEST(PageFinder, FindsAPageAfterASearchForAnotherStoppedAtAnyStep) {
  // As when a press asks for another page while the pager looks a block up. The
  // finder must not take the chapter for one that it cannot read, and skip it.
  bool more = true;
  for (int steps = 0; more; ++steps) {
    ASSERT_LT(steps, 1000);
    Fixture f;
    f.Open({Paragraphs(400), Paragraphs(1)});
    f.finder.Go({.chapter = 0, .entry = Entry::kStart, .place = {}, .direction = 1});
    ASSERT_EQ(f.Look(), Found::kPage);
    f.finder.Go({.chapter = 0, .entry = Entry::kDown, .place = {.block = 200}, .direction = 1});
    Found found = f.finder.SeekStep();
    while (found == Found::kSeeking) {
      found = f.finder.SeekStep();
    }
    ASSERT_EQ(found, Found::kPaging);
    for (int step = 0; step < steps && more; ++step) {
      more = f.finder.PageStep();
    }
    f.finder.Go({.chapter = 0, .entry = Entry::kDown, .place = {.block = 300}, .direction = 1});
    ASSERT_EQ(f.Look(), Found::kPage) << "after " << steps << " steps";
    ASSERT_EQ(f.finder.Chapter(), 0U) << "after " << steps << " steps";
    ASSERT_EQ(f.finder.Page().first, (ChapterPlace{.block = 300})) << "after " << steps << " steps";
  }
}

TEST(PageFinder, FindsThePageWhereABookWasLeft) {
  Fixture fixture;
  fixture.Open({NotImported(), Paragraphs(12)});
  bn::epub::SavedPlace place;
  bn::epub::PlaceTheBook(fixture.bundle.Book(), place);
  place.chapter = 1;
  place.block = 7;
  place.into = 0;

  fixture.finder.GoWhereLeft(place);
  ASSERT_EQ(fixture.Look(), Found::kPage);
  EXPECT_EQ(fixture.finder.Chapter(), 1U);
  EXPECT_EQ(fixture.finder.Page().first, (ChapterPlace{.block = 7, .into = 0}));
  ASSERT_FALSE(fixture.finder.Lines().empty());
  EXPECT_EQ(fixture.finder.Lines()[0].block, 7U);
}

// Searches for the page that `go` requests, in the second of three chapters,
// once for each read that the search makes, with the card failing that read
// and no other. The chapter is longer than the 4 KB that the file reads at
// once, so the search reads the card at each of its stages. Returns how many
// reads it failed.
template <typename Go>
std::size_t FailEachReadOfASearch(Go go) {
  const std::vector<BookChapter> chapters = {Paragraphs(3), WithId(600, 500, "there"), Paragraphs(3)};
  // The page that the search finds when no read fails.
  ChapterPlace wanted;
  {
    Fixture fixture;
    fixture.Open(chapters);
    go(fixture);
    EXPECT_EQ(fixture.Look(), Found::kPage);
    EXPECT_EQ(fixture.finder.Chapter(), 1U);
    wanted = fixture.finder.Page().first;
  }
  std::size_t failed = 0;
  for (int after = 0; after < 1000; ++after) {
    Fixture fixture;
    fixture.Open(chapters);
    go(fixture);
    const PageFinder::Goal goal = fixture.finder.Wanted();
    fixture.storage.failReadAfter = after;
    const Found found = fixture.Look();
    if (fixture.storage.readsFailed == 0) {
      // The search made no more reads than succeeded.
      EXPECT_EQ(found, Found::kPage) << "after " << after << " reads";
      return failed;
    }
    ++failed;
    // The finder does not skip the chapter. The search ends with its goal
    // unchanged, and the same search then finds the page, once the caller has
    // opened the file again.
    EXPECT_EQ(found, Found::kCardFailed) << "after " << after << " reads";
    EXPECT_EQ(fixture.finder.Wanted().chapter, goal.chapter) << "after " << after << " reads";
    EXPECT_EQ(fixture.finder.Wanted().entry, goal.entry) << "after " << after << " reads";
    EXPECT_EQ(fixture.file.Reopen(fixture.storage, "/book.bundle"), bn::core::StorageStatus::kOk);
    fixture.finder.Again();
    EXPECT_EQ(fixture.Look(), Found::kPage) << "after " << after << " reads";
    EXPECT_EQ(fixture.finder.Chapter(), 1U) << "after " << after << " reads";
    EXPECT_EQ(fixture.finder.Page().first, wanted) << "after " << after << " reads";
  }
  ADD_FAILURE() << "the search never ran without a failed read";
  return failed;
}

TEST(PageFinder, ReportsAFailedReadOfTheCardAndDoesNotSkipTheChapter) {
  // A page in the middle of the chapter. The finder reads the chapter's record
  // and opens its segment, and the pager reads the page's blocks.
  const std::size_t failed = FailEachReadOfASearch([](Fixture& fixture) {
    fixture.finder.Go({.chapter = 1, .entry = Entry::kDown, .place = {.block = 300, .into = 0}, .direction = 1});
  });
  EXPECT_GE(failed, 3U);
}

TEST(PageFinder, FindsWhereABookWasLeftAfterAFailedReadOfTheCard) {
  // The place under the bundle's own text rules, which the finder reads
  // nothing more to find.
  std::size_t failed = FailEachReadOfASearch([](Fixture& fixture) {
    bn::epub::SavedPlace place;
    bn::epub::PlaceTheBook(fixture.bundle.Book(), place);
    place.chapter = 1;
    place.block = 400;
    fixture.finder.GoWhereLeft(place);
  });
  EXPECT_GE(failed, 3U);
  // The place under other text rules, which the finder finds by where its
  // block began in the source. Each paragraph begins 100 bytes after the one
  // before it.
  failed = FailEachReadOfASearch([](Fixture& fixture) {
    bn::epub::SavedPlace place;
    bn::epub::PlaceTheBook(fixture.bundle.Book(), place);
    place.textRules = static_cast<std::uint16_t>(place.textRules + 1);
    place.chapter = 1;
    place.source = 40100;
    fixture.finder.GoWhereLeft(place);
  });
  EXPECT_GE(failed, 3U);
}

TEST(PageFinder, FindsThePageAboutAnIdAfterAFailedReadOfTheCard) {
  const std::size_t failed = FailEachReadOfASearch([](Fixture& fixture) { fixture.finder.Go(AtAnId(1), "there"); });
  EXPECT_GE(failed, 4U);
}

}  // namespace
