#include "books/page_finder.h"

#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "books/book_shelf.h"
#include "books/page_count.h"
#include "books/page_pictures.h"
#include "bundle_builder.h"
#include "clock_fakes.h"
#include "core/block_file.h"
#include "core/byte_map.h"
#include "core/input.h"
#include "core/storage.h"
#include "display_fakes.h"
#include "draw/font.h"
#include "epub/bundle.h"
#include "epub/import_reason.h"
#include "epub/place_file.h"
#include "finder_fixture.h"
#include "font_image.h"
#include "hw/plane_panel.h"
#include "input_fakes.h"
#include "layout/chapter_lines.h"
#include "layout/face_setting.h"
#include "layout/paragraph_setter.h"
#include "reader/page_preparation.h"
#include "storage_fakes.h"
#include "ui/glyph_panel.h"

namespace {

using bn::layout::ChapterLine;
using bn::layout::ChapterPlace;
using bn::reader::PageFinder;
using bn::test::BookChapter;
using bn::test::BookParagraph;
using bn::test::finder::Fixture;
using bn::test::finder::Paragraphs;
using bn::test::finder::SerifFace;
using Found = PageFinder::Found;
using Entry = PageFinder::Entry;

BookChapter NotImported() {
  BookChapter chapter;
  chapter.imported = false;
  return chapter;
}

// A chapter of which only the first `count` paragraphs are imported.
BookChapter Started(std::size_t count) {
  BookChapter chapter = Paragraphs(count);
  chapter.state = bn::epub::ChapterState::kStarted;
  return chapter;
}

// A chapter that was imported and has no content.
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

// The goal for an entry of the table of contents that points to an id in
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
  // The image has one size, so the setting uses it for both requests.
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

  // Two chapters with identical paragraphs have different keys.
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

  // The finder does not skip the chapter when it enters from the previous one.
  fixture.finder.Go({.chapter = 1, .entry = Entry::kStart, .place = {}, .direction = 1});
  ASSERT_EQ(fixture.Look(), Found::kNotImported);
  EXPECT_EQ(fixture.finder.Wanted().chapter, 1U);
  EXPECT_EQ(fixture.finder.Wanted().entry, Entry::kStart);

  // After the import, Again() finds the same page.
  fixture.file.Close();
  fixture.Open({Paragraphs(3), Paragraphs(2), Paragraphs(3)});
  fixture.finder.Again();
  ASSERT_EQ(fixture.Look(), Found::kPage);
  EXPECT_EQ(fixture.finder.Chapter(), 1U);
  EXPECT_EQ(fixture.finder.Lines().size(), 2U);
}

TEST(PageFinder, ShowsAPageOfAChaptersStartOnlyWhereTheStartGoesOnPastIt) {
  // A page has five lines, so the start has one page and two more lines.
  Fixture fixture;
  fixture.Open({Started(7), Paragraphs(3)});
  fixture.finder.Go({.chapter = 0, .entry = Entry::kStart, .place = {}, .direction = 1});
  ASSERT_EQ(fixture.Look(), Found::kPage);
  EXPECT_TRUE(fixture.finder.HasStart(0));
  const std::vector<ChapterLine> first = Copy(fixture.finder.Lines());
  const ChapterPlace next = fixture.finder.Page().next;
  EXPECT_EQ(next, (ChapterPlace{.block = 5, .into = 0}));
  // The finder does not count the pages of a start. It also does not lay out
  // the next page ahead, because that page reaches the end of the start, or
  // look in the next chapter.
  EXPECT_FALSE(fixture.finder.CanCount(0));
  EXPECT_FALSE(fixture.finder.CountKey(0));
  fixture.finder.AheadStep(0, next, {fixture.clock, UINT64_MAX});
  EXPECT_FALSE(fixture.finder.AheadSet(0, next));
  EXPECT_FALSE(fixture.finder.CanFindNext(0));

  // The next page needs the whole chapter.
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
  // The whole chapter has the same first page as its start.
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
  fixture.finder.AheadStep(0, second, {fixture.clock, UINT64_MAX});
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
    fixture.finder.AheadStep(0, fixture.finder.Page().next, {fixture.clock, UINT64_MAX});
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
  // The caller searches in another chapter.
  fixture.finder.Go({.chapter = 1, .entry = Entry::kStart, .place = {}, .direction = 1});
  ASSERT_EQ(fixture.Look(), Found::kNotImported);
  EXPECT_GE(fixture.finder.StartWanted().characters, PageFinder::kStartCharacters);
  // The finder advances to the next chapter itself, because the whole first
  // chapter has no more text than its start.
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
  // A chapter of which nothing is imported.
  fixture.file.Close();
  fixture.Open({NotImported(), Paragraphs(3)});
  fixture.finder.Go({.chapter = 0, .entry = Entry::kEnd, .place = {}, .direction = -1});
  ASSERT_EQ(fixture.Look(), Found::kNotImported);
  EXPECT_EQ(fixture.finder.StartWanted().characters, 0U);
}

TEST(PageFinder, AsksForTheStartOfAChapterForItsFirstPageOrAnIdAndForAllOfItOtherwise) {
  Fixture fixture;
  fixture.Open({Paragraphs(3), NotImported(), NotImported()});
  // The body class is not settled, so the finder requests enough to settle it.
  constexpr std::uint32_t kUnsettled = PageFinder::kStartCharacters + std::uint32_t{bn::layout::kBodyClassCharacters};
  // Down from the last line of the previous chapter.
  fixture.finder.Go({.chapter = 0, .entry = Entry::kDown, .place = {.block = 3, .into = 0}, .direction = 1});
  ASSERT_EQ(fixture.Look(), Found::kNotImported);
  EXPECT_EQ(fixture.finder.Wanted().chapter, 1U);
  EXPECT_EQ(fixture.finder.StartWanted().characters, kUnsettled);
  EXPECT_EQ(fixture.finder.StartWanted().id, "");
  fixture.finder.Go(AtAnId(1), "part");
  ASSERT_EQ(fixture.Look(), Found::kNotImported);
  EXPECT_EQ(fixture.finder.StartWanted().characters, kUnsettled);
  EXPECT_EQ(fixture.finder.StartWanted().id, "part");
  // A place inside the chapter, and the place where the reader left the book.
  fixture.finder.Go({.chapter = 1, .entry = Entry::kDown, .place = {.block = 8, .into = 0}, .direction = 1});
  ASSERT_EQ(fixture.Look(), Found::kNotImported);
  EXPECT_EQ(fixture.finder.StartWanted().characters, 0U);
  bn::epub::SavedPlace place;
  bn::epub::PlaceTheBook(fixture.bundle.Book(), place);
  place.chapter = 1;
  fixture.finder.GoWhereLeft(place);
  ASSERT_EQ(fixture.Look(), Found::kNotImported);
  EXPECT_EQ(fixture.finder.StartWanted().characters, 0U);

  // The body class is settled, so the finder requests only enough for the page.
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
  // After the import, the finder still looks for the id.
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
    // The finder keeps the place where the reader left the book.
    fixture.file.Close();
    fixture.Open({Paragraphs(40)});
    fixture.finder.Again();
    ASSERT_EQ(fixture.Look(), Found::kPage);
    EXPECT_EQ(fixture.finder.Page().first, (ChapterPlace{.block = block, .into = 0}));
  }
}

TEST(PageFinder, NeedsAllOfAChapterForAPlaceThatWasLeftUnderOtherTextRules) {
  // The finder looks for this place by its source position, which may be after
  // the start. Paragraph n begins at byte 100 * (n + 1) of the document.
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
  EXPECT_EQ(fixture.finder.Wanted().place, (ChapterPlace{.block = 23, .into = 0}));
  // The next search has no id, and does not use the previous one.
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
    // The finder copies the id.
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
  // The viewer requests the chapter before chapter 0 as 0 - 1.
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

  // From the previous chapter, and from the next one.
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

  fixture.finder.Go({.chapter = 0, .entry = Entry::kStart, .place = {}, .direction = 1});
  ASSERT_EQ(fixture.Look(), Found::kPage);
  ASSERT_EQ(fixture.finder.Lines().size(), 3U);
  const ChapterPlace end = fixture.finder.Page().next;
  ASSERT_EQ(end, fixture.finder.End());
  // The finder finds the note down from the last line, and at the chapter's
  // end.
  fixture.finder.Go({.chapter = 0, .entry = Entry::kDown, .place = end, .direction = 1});
  ASSERT_EQ(fixture.Look(), Found::kCutShort);
  EXPECT_EQ(fixture.finder.OpenRecord().state, bn::epub::ChapterState::kCutShort);
  EXPECT_TRUE(fixture.finder.Lines().empty());
  fixture.finder.Go({.chapter = 0, .entry = Entry::kEnd, .place = {}, .direction = -1});
  EXPECT_EQ(fixture.Look(), Found::kCutShort);
}

TEST(PageFinder, ResumesCountingTheSamePageAfterYieldingToInput) {
  Fixture fixture;
  fixture.Open({Paragraphs(12)});
  fixture.finder.Go({.chapter = 0, .entry = Entry::kStart, .place = {}, .direction = 1});
  ASSERT_EQ(fixture.Look(), Found::kPage);
  const auto next = fixture.finder.Page().next;
  bn::test::FakeInput input;
  input.Press(bn::core::Button::kUp, 0);
  ASSERT_EQ(fixture.finder.CountStep({}, {fixture.clock, UINT64_MAX, &input}), PageFinder::Counted::kMore);
  bn::core::InputEvent event{};
  ASSERT_TRUE(input.Next(event));
  ASSERT_EQ(fixture.finder.CountStep({}, {fixture.clock, UINT64_MAX, &input}), PageFinder::Counted::kPage);
  EXPECT_EQ(fixture.finder.CountedPage().next, next);
}

TEST(PageFinder, CountsAChaptersPagesLayingOutEachBlockOnce) {
  // Each paragraph has seven lines, and a page has five.
  std::string text;
  for (int i = 0; i < 48; ++i) {
    text += "abcde ";
  }
  BookChapter chapter;
  for (int i = 0; i < 10; ++i) {
    chapter.blocks.push_back(BookParagraph(text));
  }
  Fixture fixture;
  fixture.Open({chapter});
  // The setter counts the blocks that the pager passes to it.
  const bn::layout::ParagraphSetter* const setter = fixture.finder.LendSetter();
  ASSERT_NE(setter, nullptr);
  fixture.finder.Go({.chapter = 0, .entry = Entry::kStart, .place = {}, .direction = 1});
  ASSERT_EQ(fixture.Look(), Found::kPage);
  fixture.finder.AheadStep(0, fixture.finder.Page().next, {fixture.clock, UINT64_MAX});
  fixture.finder.CopyAhead();
  ASSERT_TRUE(fixture.finder.CanCount(0));

  const std::uint32_t before = setter->Uses();
  ChapterPlace from;
  int pages = 0;
  while (from != fixture.finder.End()) {
    PageFinder::Counted counted = PageFinder::Counted::kMore;
    while (counted == PageFinder::Counted::kMore) {
      counted = fixture.finder.CountStep(from, {fixture.clock, UINT64_MAX});
    }
    ASSERT_EQ(counted, PageFinder::Counted::kPage);
    from = fixture.finder.CountedPage().next;
    ++pages;
  }
  EXPECT_EQ(pages, 14);
  EXPECT_EQ(setter->Uses() - before, 10U);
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
  fixture.finder.AheadStep(0, page.next, {fixture.clock, UINT64_MAX});
  ASSERT_TRUE(preparation.NeedsDrawing(0, page.next));
  fixture.finder.CopyAhead();

  ASSERT_TRUE(preparation.CanCount(0, page.next, 1));
  preparation.CountStep(0, page, {fixture.clock, UINT64_MAX});
  EXPECT_FALSE(preparation.CanCount(0, page.next, 1));
  EXPECT_FALSE(preparation.NumberOf(0, fixture.finder.AheadPage()));
  preparation.PageShown();
  ASSERT_TRUE(preparation.CanCount(0, page.next, 1));
  for (int turn = 0; turn < 10 && preparation.CanCount(0, page.next, UINT64_MAX); ++turn) {
    preparation.CountStep(0, page, {fixture.clock, UINT64_MAX});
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
    // The goal of the page shown after a change of the text size.
    const auto aligning = preparation.AlignStep(
        shelf, {.chapter = 0, .entry = Entry::kAbout, .place = {.block = 7, .into = 0}, .direction = 0}, false,
        {fixture.clock, 0});
    EXPECT_EQ(aligning == bn::reader::PagePreparation::Aligning::kDone, started);
  }
}

TEST(PagePreparation, ReturnsACountedPageOnlyForARequestThatCouldBeginBetweenTwo) {
  // The counted pages begin at paragraphs 0, 5, 10, and 15.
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
    preparation.CountStep(0, page, {fixture.clock, UINT64_MAX});
  }
  ASSERT_TRUE(preparation.NumberOf(0, page));
  EXPECT_EQ(counted(Entry::kUp, 12, -1), 10U);
  EXPECT_EQ(counted(Entry::kUp, 10, -1), 5U);
  EXPECT_EQ(counted(Entry::kEnd, 0, -1), 15U);
  // The viewer can show the counted page when it lays out the page shown again,
  // but not for an entry of the contents, whose page begins with the heading.
  EXPECT_EQ(counted(Entry::kAbout, 12, 0), 10U);
  EXPECT_FALSE(counted(Entry::kAbout, 12, 1));
  // The next page, and the page where the reader left the book.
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

  // The second and the third of a chapter's four pages.
  fixture.Open({Paragraphs(20)});
  fixture.finder.Go({.chapter = 0, .entry = Entry::kDown, .place = {.block = 5, .into = 0}, .direction = 1});
  ASSERT_EQ(fixture.Look(), Found::kPage);
  const bn::layout::ChapterPage page = fixture.finder.Page();
  fixture.finder.AheadStep(0, page.next, {fixture.clock, UINT64_MAX});
  bn::reader::PagePreparation preparation(fixture.finder, fixture.setting, fixture.clock, fixture.stream,
                                          fixture.storage);
  ASSERT_TRUE(preparation.NeedsDrawing(0, page.next));

  // The viewer draws the next page, which uses every face.
  bn::test::FakeDisplay display;
  bn::hw::PlanePanel planes{display, fixture.clock};
  bn::ui::GlyphPanel panel{planes, fixture.clock, fixture.fonts};
  bn::reader::PagePictures pictures{fixture.storage, fixture.clock, "/cache", 4, 400};
  bn::test::FakeInput input;
  input.Press(bn::core::Button::kDown, 0);
  int steps = 0;
  const auto draw = [&holdEveryFace, &steps](bool first) {
    EXPECT_EQ(first, steps == 0);
    if (++steps == 1) {
      return bn::reader::PagePreparation::Drawing::kMore;
    }
    holdEveryFace();
    return bn::reader::PagePreparation::Drawing::kDone;
  };
  ASSERT_TRUE(preparation.DrawStep({fixture.clock, UINT64_MAX, &input}, pictures, panel, planes, draw));
  ASSERT_EQ(steps, 1);
  bn::core::InputEvent event{};
  ASSERT_TRUE(input.Next(event));
  ASSERT_TRUE(preparation.DrawStep({fixture.clock, UINT64_MAX, &input}, pictures, panel, planes, draw));
  ASSERT_EQ(steps, 2);
  ASSERT_GT(fixture.fonts.Held(), PageFinder::kKeptFaces);
  const std::size_t held = fixture.fonts.Held();

  // The finder does not lay out the previous page. After Forget(), it does not
  // lay out the next page again.
  const PageFinder::Goal up{.chapter = 0, .entry = Entry::kUp, .place = page.first, .direction = -1};
  ASSERT_TRUE(fixture.finder.CanSetBefore(up));
  fixture.finder.BeforeStep(up, {fixture.clock, UINT64_MAX});
  EXPECT_EQ(fixture.fonts.Held(), held);
  EXPECT_FALSE(fixture.finder.CanSetBefore(up));
  EXPECT_FALSE(fixture.finder.CanTakeAhead(up));
  fixture.finder.Forget();
  ASSERT_TRUE(fixture.finder.CanSetAhead(0));
  fixture.finder.AheadStep(0, page.next, {fixture.clock, UINT64_MAX});
  EXPECT_EQ(fixture.fonts.Held(), held);
  EXPECT_FALSE(fixture.finder.CanSetAhead(0));
  EXPECT_FALSE(fixture.finder.AheadSet(0, page.next));

  // Once the drawing is discarded, the finder releases the faces and lays out
  // the next page.
  preparation.Discard();
  fixture.finder.Forget();
  fixture.finder.AheadStep(0, page.next, {fixture.clock, UINT64_MAX});
  EXPECT_LE(fixture.fonts.Held(), PageFinder::kKeptFaces);
  EXPECT_TRUE(fixture.finder.AheadSet(0, page.next));
}

TEST(PageFinder, LaysOutOneStepAtATimeWhileAPressWaits) {
  Fixture fixture;
  fixture.Open({Paragraphs(12)});
  fixture.finder.Go({.chapter = 0, .entry = Entry::kStart, .place = {}, .direction = 1});
  ASSERT_EQ(fixture.Look(), Found::kPage);
  const ChapterPlace next = fixture.finder.Page().next;
  bn::test::FakeInput input;
  input.Press(bn::core::Button::kDown, 0);
  fixture.finder.AheadStep(0, next, {fixture.clock, UINT64_MAX, &input});
  ASSERT_TRUE(fixture.finder.SettingAhead());
  for (int i = 0; i < 1000 && fixture.finder.SettingAhead(); ++i) {
    fixture.finder.AheadStep(0, next, {fixture.clock, UINT64_MAX, &input});
  }
  EXPECT_TRUE(input.Pending());
  EXPECT_TRUE(fixture.finder.AheadSet(0, next));
}

TEST(PageFinder, TakesAPageLaidOutAheadThatMatchesTheOneLaidOutOnRequest) {
  Fixture fixture;
  fixture.Open({Paragraphs(12)});
  fixture.finder.Go({.chapter = 0, .entry = Entry::kStart, .place = {}, .direction = 1});
  ASSERT_EQ(fixture.Look(), Found::kPage);
  const ChapterPlace next = fixture.finder.Page().next;
  ASSERT_NE(next, ChapterPlace{});

  ASSERT_TRUE(fixture.finder.CanSetAhead(0));
  EXPECT_FALSE(fixture.finder.CanSetAhead(1));
  int turns = 0;
  do {
    fixture.finder.AheadStep(0, next, {fixture.clock, fixture.clock.now + 50});
    ++turns;
  } while (fixture.finder.SettingAhead() && turns < 10000);
  const PageFinder::Goal down{.chapter = 0, .entry = Entry::kDown, .place = next, .direction = 1};
  ASSERT_TRUE(fixture.finder.CanTakeAhead(down));
  EXPECT_FALSE(fixture.finder.CanTakeAhead({.chapter = 0, .entry = Entry::kDown, .place = {}, .direction = 1}));
  ASSERT_EQ(fixture.finder.TakeAhead(down), Found::kPage);
  EXPECT_TRUE(fixture.finder.CameAhead());
  const std::vector<ChapterLine> ahead = Copy(fixture.finder.Lines());
  const ChapterPlace aheadFirst = fixture.finder.Page().first;

  // The same page, laid out by a search.
  fixture.finder.ForgetCameAhead();
  fixture.finder.Go(down);
  ASSERT_EQ(fixture.Look(), Found::kPage);
  EXPECT_FALSE(fixture.finder.CameAhead());
  EXPECT_EQ(fixture.finder.Page().first, aheadFirst);
  ExpectSameLines(ahead, Copy(fixture.finder.Lines()));
}

TEST(PageFinder, FindsAPageOfTheSameChapterWhereverItAbandonsAnotherSearch) {
  // For a search for a block and a search for an id: abandons the search after
  // each possible number of steps, and searches for the chapter's first page.
  for (const std::string_view id : {"", "here"}) {
    Fixture fixture;
    fixture.Open({WithId(300, 250, "here"), Paragraphs(3)});
    const PageFinder::Goal start{.chapter = 0, .entry = Entry::kStart, .place = {}, .direction = 1};
    const PageFinder::Goal about{
        .chapter = 0, .entry = Entry::kAbout, .place = {.block = 280, .into = 0}, .direction = 0};
    bool over = false;
    std::size_t steps = 0;
    for (; !over && steps < 1000; ++steps) {
      // Open the chapter, and make the pager forget the blocks' locations.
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

// Finds the last page of chapter 0, sets `end` to the place where it ends, and
// makes the finder record that the next page is in another chapter.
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
  fixture.finder.AheadStep(0, end, {fixture.clock, UINT64_MAX});
  EXPECT_FALSE(fixture.finder.CanSetAhead(0));
  EXPECT_FALSE(fixture.finder.AheadSet(0, end));
}

TEST(PageFinder, FindsTheFirstPageOfTheNextChapterAheadAndTakesItAtAnyStep) {
  // The next chapter that has content is the third.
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
      fixture.finder.NextChapterStep({fixture.clock, 0});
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
      // The finder has closed the chapter shown, so it can do no more work
      // there.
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
    // The search continues from there.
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
      fixture.finder.NextChapterStep({fixture.clock, 0});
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
    // While the next chapter is not imported, the chapter shown stays open, so
    // the finder can lay out the previous page.
    Fixture fixture;
    fixture.Open({Paragraphs(7), NotImported()});
    ChapterPlace end;
    ShowLastPage(fixture, end);
    ASSERT_TRUE(fixture.finder.CanFindNext(0));
    fixture.finder.NextChapterStep({fixture.clock, UINT64_MAX});
    EXPECT_FALSE(fixture.finder.CanFindNext(0));
    EXPECT_FALSE(fixture.finder.AheadSet(0, end));
    EXPECT_TRUE(fixture.finder.HasOpen(0));
    EXPECT_TRUE(fixture.finder.CanCount(0));
    const PageFinder::Goal before{.chapter = 0, .entry = Entry::kDown, .place = {}, .direction = -1};
    ASSERT_TRUE(fixture.finder.CanSetBefore(before));
    fixture.finder.BeforeStep(before, {fixture.clock, UINT64_MAX});
    EXPECT_TRUE(fixture.finder.CanTakeAhead(before));

    ASSERT_TRUE(bn::test::WriteBundle(fixture.storage, "/imported.bundle", {Paragraphs(7), Paragraphs(3)}));
    fixture.bundle.Close();
    fixture.file.Close();
    ASSERT_EQ(fixture.file.Open(fixture.storage, "/imported.bundle", bn::core::OpenMode::kRead),
              bn::core::StorageStatus::kOk);
    ASSERT_EQ(fixture.bundle.Open(fixture.file), bn::epub::BundleStatus::kOk);
    fixture.finder.Book(fixture.bundle, fixture.file, {});
    ASSERT_TRUE(fixture.finder.CanFindNext(0));
    fixture.finder.NextChapterStep({fixture.clock, UINT64_MAX});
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
      fixture.finder.NextChapterStep({fixture.clock, UINT64_MAX});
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
  fixture.finder.AheadStep(0, next, {fixture.clock, UINT64_MAX});
  const PageFinder::Goal down{.chapter = 0, .entry = Entry::kDown, .place = next, .direction = 1};
  ASSERT_TRUE(fixture.finder.CanTakeAhead(down));

  fixture.finder.Forget();
  EXPECT_FALSE(fixture.finder.CanTakeAhead(down));
  EXPECT_TRUE(fixture.finder.CanSetAhead(0));
}

TEST(PageFinder, AbandonsThePageItIsLayingOutAheadAsItLendsItsSetter) {
  Fixture fixture;
  fixture.Open({Paragraphs(12)});
  fixture.finder.Go({.chapter = 0, .entry = Entry::kStart, .place = {}, .direction = 1});
  ASSERT_EQ(fixture.Look(), Found::kPage);
  const ChapterPlace next = fixture.finder.Page().next;
  // After one step, the setter has part of the next page.
  fixture.finder.AheadStep(0, next, {fixture.clock, 0});
  ASSERT_TRUE(fixture.finder.SettingAhead());
  EXPECT_NE(fixture.finder.LendSetter(), nullptr);
  EXPECT_FALSE(fixture.finder.SettingAhead());
  // The finder lays out the page again from its beginning.
  const PageFinder::Goal down{.chapter = 0, .entry = Entry::kDown, .place = next, .direction = 1};
  EXPECT_TRUE(fixture.finder.CanSetAhead(0));
  fixture.finder.AheadStep(0, next, {fixture.clock, UINT64_MAX});
  EXPECT_TRUE(fixture.finder.CanTakeAhead(down));
  fixture.finder.Stop();
  EXPECT_EQ(fixture.finder.LendSetter(), nullptr);
}

TEST(PageFinder, FindsAPageAfterASearchForAnotherStoppedAtAnyStep) {
  // A press can interrupt the pager while it looks up a block. The next search
  // must not mistake this for a chapter that it cannot read, and skip the
  // chapter.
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

// Searches for the page that `go` requests in the second of three chapters, and
// repeats the search once for each of its reads, which then fails. The chapter
// is longer than the 4 KB that the file reads at once, so each stage of the
// search reads the card. Returns the number of reads that failed.
template <typename Go>
std::size_t FailEachReadOfASearch(Go go) {
  const std::vector<BookChapter> chapters = {Paragraphs(3), WithId(600, 500, "there"), Paragraphs(3)};
  // The page found if no read fails.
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
      // The search finished before the read that would have failed.
      EXPECT_EQ(found, Found::kPage) << "after " << after << " reads";
      return failed;
    }
    ++failed;
    // The finder keeps the goal instead of skipping the chapter, and finds the
    // page after the caller opens the file again.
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
  // At least three reads: the chapter's record, its segment, and the blocks of
  // the page.
  const std::size_t failed = FailEachReadOfASearch([](Fixture& fixture) {
    fixture.finder.Go({.chapter = 1, .entry = Entry::kDown, .place = {.block = 300, .into = 0}, .direction = 1});
  });
  EXPECT_GE(failed, 3U);
}

TEST(PageFinder, FindsWhereABookWasLeftAfterAFailedReadOfTheCard) {
  // A place under the bundle's own text rules, which the finder uses without
  // another read.
  std::size_t failed = FailEachReadOfASearch([](Fixture& fixture) {
    bn::epub::SavedPlace place;
    bn::epub::PlaceTheBook(fixture.bundle.Book(), place);
    place.chapter = 1;
    place.block = 400;
    fixture.finder.GoWhereLeft(place);
  });
  EXPECT_GE(failed, 3U);
  // A place under other text rules, which the finder looks for by its source
  // position. Paragraph n begins at byte 100 * (n + 1) of the document.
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
