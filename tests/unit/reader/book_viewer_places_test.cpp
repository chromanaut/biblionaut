#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "books/card_paths.h"
#include "books/trace_ids.h"
#include "bundle_builder.h"
#include "core/storage.h"
#include "core/trace.h"
#include "core/trace_stream.h"
#include "epub/bundle.h"
#include "epub/chapter_import.h"
#include "epub/import_reason.h"
#include "epub/place_file.h"
#include "layout/chapter_lines.h"
#include "reader/book_viewer.h"
#include "storage_fakes.h"
#include "test_books.h"
#include "trace_fakes.h"
#include "viewer_fixture.h"

// The place where the book viewer leaves a book, and the pages shown before.

namespace {

using bn::core::Button;
using bn::epub::ImportReason;
using bn::epub::SavedPlace;
using bn::reader::BookViewer;
using bn::test::BookChapter;
using bn::test::BookParagraph;
using bn::test::viewer::CutShort;
using bn::test::viewer::EndsEarly;
using bn::test::viewer::Fixture;
using bn::test::viewer::Short;
using State = BookViewer::State;

TEST(BookViewer, ProfilesPageWorkAndTheDeferredSaveOnlyAtLevelThree) {
  Fixture fixture;
  fixture.Book("book", {Short(30)});
  fixture.Start();
  bn::test::TraceFixture<1024> captured;
  fixture.Settle();
  fixture.Go(Button::kDown);
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  ASSERT_EQ(fixture.viewer->PlacesSaved(), 1U);

  std::array<bn::core::TraceRecord, 1024> records{};
  const auto events = std::span{records}.first(captured.tracer.Drain(records));
  const auto count = [events](bn::core::SpanId id) {
    return std::ranges::count(events, id, &bn::core::TraceRecord::id);
  };
  EXPECT_EQ(count(bn::reader::kSpanViewerDraw) > 0, BN_TRACE_LEVEL >= 3);
  EXPECT_EQ(count(bn::reader::kSpanViewerPanel) > 0, BN_TRACE_LEVEL >= 3);
  EXPECT_EQ(count(bn::reader::kSpanViewerSave), BN_TRACE_LEVEL >= 3 ? 1 : 0);
}

// ---- Where a book was left ----

TEST(BookViewer, GivesInputATurnBetweenSavingProgressAndPreparingAnotherPage) {
  Fixture fixture;
  // Leave the next page for the same turn in which the save becomes due.
  fixture.layoutDuringRefresh = []() noexcept { return false; };
  fixture.Book("book", {Short(60)});
  fixture.Start();
  fixture.Settle();
  fixture.Press(Button::kDown);
  fixture.TickUntilShown();
  ASSERT_TRUE(fixture.viewer->WorkWaiting());
  fixture.clock.now += BookViewer::kSaveAfterUs;
  bn::test::TraceFixture<128> trace;
  fixture.switcher->Tick();
  EXPECT_EQ(fixture.viewer->PlacesSaved(), 1U);
  EXPECT_TRUE(fixture.viewer->WorkWaiting());
  std::array<bn::core::TraceRecord, 128> records{};
  const auto saved = std::span{records}.first(trace.tracer.Drain(records));
  for (const auto& record : saved) {
    EXPECT_NE(record.id, bn::reader::kSpanViewerLayoutAhead);
    EXPECT_NE(record.id, bn::reader::kSpanViewerDrawAhead);
    EXPECT_NE(record.id, bn::reader::kSpanViewerCount);
  }
  fixture.Settle();
  EXPECT_FALSE(fixture.viewer->WorkWaiting());
}

TEST(BookViewer, SavesWhereABookWasLeftOnceAPageHasBeenShownHalfASecond) {
  Fixture fixture;
  fixture.Book("book", {Short(30)});
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kDown);
  ASSERT_EQ(fixture.Where(), "chapter 1 at 9+0");
  EXPECT_EQ(fixture.LeftAt("book"), "nowhere");
  fixture.Wait(BookViewer::kSaveAfterUs - 20'000);
  EXPECT_EQ(fixture.LeftAt("book"), "nowhere");
  fixture.Wait(40'000);
  EXPECT_EQ(fixture.LeftAt("book"), "chapter 1 at 9+0");
  EXPECT_EQ(fixture.viewer->PlacesSaved(), 1U);
  const std::expected<SavedPlace, bn::epub::PlaceStatus> left = fixture.Left("book");
  ASSERT_TRUE(left.has_value());
  const SavedPlace& place = *left;
  // The tenth paragraph, which began 1,000 bytes into the source.
  EXPECT_EQ(place.source, 1000U);
  EXPECT_EQ(place.into, 0U);
  EXPECT_TRUE(fixture.Said("book: its place is saved, chapter 1 at 9+0, in ")) << fixture.AllLines();
  // Only once: the viewer saves nothing more while the page stays longer.
  const int writes = fixture.storage.writes;
  fixture.Wait(5'000'000);
  EXPECT_EQ(fixture.storage.writes, writes);
  EXPECT_EQ(fixture.viewer->PlacesSaved(), 1U);
}

TEST(BookViewer, SavesNoneOfThePagesTurnedThroughBeforeHalfASecond) {
  Fixture fixture;
  fixture.Book("book", {Short(60)});
  fixture.Start();
  fixture.Settle();
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  ASSERT_EQ(fixture.LeftAt("book"), "chapter 1 at 0+0");
  for (int page = 0; page < 3; ++page) {
    fixture.Go(Button::kDown);
    fixture.Wait(100'000);
  }
  ASSERT_EQ(fixture.Where(), "chapter 1 at 27+0");
  EXPECT_EQ(fixture.LeftAt("book"), "chapter 1 at 0+0");
  EXPECT_EQ(fixture.viewer->PlacesSaved(), 1U);
  fixture.Wait(BookViewer::kSaveAfterUs);
  EXPECT_EQ(fixture.LeftAt("book"), "chapter 1 at 27+0");
  EXPECT_EQ(fixture.viewer->PlacesSaved(), 2U);
}

TEST(BookViewer, SavesThePlaceOfThePageShownAndIsThenIdleWhileTheMenuStaysOpen) {
  Fixture fixture;
  fixture.Book("book", {Short(30)});
  fixture.Start();
  fixture.Settle();
  // Confirm comes while the panel refreshes the page that Down shows, so the
  // menu opens before the page's place is due.
  fixture.Press(Button::kDown);
  fixture.TickUntilRefreshing();
  fixture.Press(Button::kConfirm);
  fixture.Settle();
  ASSERT_TRUE(fixture.viewer->MenuOpen()) << fixture.AllLines();
  ASSERT_EQ(fixture.LeftAt("book"), "nowhere");
  EXPECT_FALSE(fixture.viewer->Idle());
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  EXPECT_TRUE(fixture.viewer->MenuOpen());
  EXPECT_EQ(fixture.LeftAt("book"), "chapter 1 at 9+0") << fixture.AllLines();
  EXPECT_TRUE(fixture.viewer->Idle());
  // Only once.
  const int writes = fixture.storage.writes;
  fixture.Wait(5'000'000);
  EXPECT_EQ(fixture.storage.writes, writes);
}

TEST(BookViewer, SavesThePlaceOfThePageShownWhileItImportsAChapterAtAPress) {
  // With the importer beside the viewer's memory, and with the memory of the
  // viewer's pages freed for it.
  for (const bool giveUp : {false, true}) {
    Fixture fixture;
    fixture.giveUpMemory = giveUp;
    // A chapter whose import takes much longer than the half second.
    fixture.EpubBook("book", "/books/book.epub", 2, 600, {0});
    fixture.Start();
    fixture.Settle();
    ASSERT_EQ(fixture.LeftAt("book"), "nowhere");
    fixture.clock.step = 10'000;
    fixture.Press(Button::kRight);
    int mostOpen = 0;
    for (int turn = 0; turn < 2000 && fixture.viewer->PlacesSaved() == 0; ++turn) {
      mostOpen = std::max(mostOpen, fixture.storage.OpenCount());
      fixture.display.busy = false;
      fixture.viewer->Tick();
    }
    EXPECT_TRUE(fixture.viewer->Importing()) << fixture.AllLines();
    EXPECT_EQ(fixture.LeftAt("book"), "chapter 1 at 0+0") << fixture.AllLines();
    // The place file is open beside the importer's files while the shelf saves.
    EXPECT_LT(mostOpen, static_cast<int>(bn::core::Storage::kMaxOpen));
    // The import goes on, and its chapter is whole.
    fixture.clock.step = 10;
    fixture.Settle();
    EXPECT_EQ(fixture.Where(), "chapter 2 at 0+0") << fixture.AllLines();
    EXPECT_EQ(fixture.StateOf("book", 1), bn::epub::ChapterState::kWhole);
    EXPECT_FALSE(fixture.Said("could not")) << fixture.AllLines();
    fixture.Wait(BookViewer::kSaveAfterUs + 1000);
    EXPECT_EQ(fixture.LeftAt("book"), "chapter 2 at 0+0");
  }
}

TEST(BookViewer, ImportsTheChapterOnceTheMenuClosesAfterTheCardRejectedThePlaceDuringItsImport) {
  // The rejected write also finishes the bundle's file, which the importer has
  // written to since its last sync, so the import ends with a note.
  for (const bool giveUp : {false, true}) {
    Fixture fixture;
    fixture.giveUpMemory = giveUp;
    fixture.EpubBook("book", "/books/book.epub", 2, 600, {0});
    fixture.Start();
    fixture.Settle();
    fixture.clock.step = 1000;
    fixture.Press(Button::kRight);
    fixture.storage.written.clear();
    for (int turn = 0; turn < 100 && fixture.storage.written.empty(); ++turn) {
      fixture.display.busy = false;
      fixture.viewer->Tick();
    }
    ASSERT_FALSE(fixture.storage.written.empty());
    ASSERT_TRUE(fixture.viewer->Importing()) << fixture.AllLines();
    ASSERT_EQ(fixture.viewer->PlacesSaved(), 0U);
    // The place is now due, and its write is the first of the next turn.
    fixture.clock.now += BookViewer::kSaveAfterUs;
    fixture.storage.failWriteAfter = 0;
    fixture.storage.written.clear();
    fixture.display.busy = false;
    fixture.viewer->Tick();
    ASSERT_EQ(fixture.storage.writesFailed, 1);
    ASSERT_NE(fixture.storage.written.front().path.find("/places/"), std::string::npos)
        << fixture.storage.written.front().path;
    fixture.clock.step = 10;
    fixture.Settle();
    EXPECT_EQ(fixture.StateOf("book", 1), bn::epub::ChapterState::kNotImported) << fixture.AllLines();
    // The note asks the reader to open and close the menu.
    fixture.Go(Button::kConfirm);
    ASSERT_TRUE(fixture.viewer->MenuOpen()) << fixture.AllLines();
    fixture.Go(Button::kBack);
    EXPECT_EQ(fixture.Where(), "chapter 2 at 0+0") << fixture.AllLines();
    EXPECT_EQ(fixture.StateOf("book", 1), bn::epub::ChapterState::kWhole) << fixture.AllLines();
    fixture.Wait(BookViewer::kSaveAfterUs + 1000);
    EXPECT_EQ(fixture.LeftAt("book"), "chapter 2 at 0+0");
  }
}

TEST(BookViewer, SavesNoPlaceWhileTheImporterCommitsAChapter) {
  // A commit syncs the bundle twice. With each of these clocks the turns end at
  // other steps of the import, and some of them end between the two syncs. The
  // whole import takes less than the half second after which a place is due.
  int between = 0;
  for (std::uint64_t step = 1000; step <= 3000; step += 100) {
    Fixture fixture;
    fixture.EpubBook("book", "/books/book.epub", 2, 1, {0});
    fixture.Start();
    fixture.Settle();
    fixture.storage.log.clear();
    const auto syncs = [&fixture] {
      return std::ranges::count(fixture.storage.log, "sync " + Fixture::BundleOf("book"));
    };
    fixture.clock.step = step;
    fixture.Press(Button::kRight);
    for (int turn = 0; turn < 2000 && syncs() == 0; ++turn) {
      fixture.display.busy = false;
      fixture.viewer->Tick();
    }
    ASSERT_EQ(fixture.viewer->PlacesSaved(), 0U) << fixture.AllLines();
    if (syncs() != 1) {
      continue;
    }
    ++between;
    fixture.clock.now += BookViewer::kSaveAfterUs;
    fixture.viewer->Tick();
    EXPECT_EQ(fixture.viewer->PlacesSaved(), 0U) << "with a clock of " << step << " us";
    fixture.clock.step = 10;
    fixture.Settle();
    EXPECT_EQ(fixture.StateOf("book", 1), bn::epub::ChapterState::kWhole);
  }
  EXPECT_GT(between, 0);
}

TEST(BookViewer, OpensABookWhereItWasLeftAtTheNextStart) {
  Fixture fixture;
  fixture.Book("a", {Short(5), Short(30)});
  fixture.Book("b", {Short(1)});
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kRight);
  fixture.Go(Button::kDown);
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  ASSERT_EQ(fixture.LeftAt("a"), "chapter 2 at 9+0");

  fixture.StartAgain();
  // The folder of places is not a book.
  EXPECT_EQ(fixture.CardBooks(), (std::vector<std::string>{"a.epub", "b.epub"}));
  EXPECT_EQ(fixture.BookPlace(), 0U);
  EXPECT_EQ(fixture.Where(), "chapter 2 at 9+0");
  EXPECT_EQ(fixture.PagesSaid(), (std::vector<std::string>{"chapter 2 at 9+0"}));
  EXPECT_TRUE(fixture.Said("book: where it was left: chapter 2 at 9+0")) << fixture.AllLines();
  // The viewer saves nothing again for the page where the book was left.
  const int writes = fixture.storage.writes;
  fixture.Wait(BookViewer::kSaveAfterUs * 2);
  EXPECT_EQ(fixture.storage.writes, writes);
  EXPECT_EQ(fixture.viewer->PlacesSaved(), 0U);
  // The pages around it are the same as before.
  fixture.Go(Button::kUp);
  EXPECT_EQ(fixture.Where(), "chapter 2 at 0+0");
  fixture.Go(Button::kUp);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
}

TEST(BookViewer, OpensABookWhereItWasLeftPartOfTheWayDownABlock) {
  Fixture fixture;
  std::string text;
  for (int word = 0; word < 60; ++word) {
    text += "xxxx ";
  }
  fixture.Book("book", {{.imported = true, .blocks = {BookParagraph(text), BookParagraph(text)}}});
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kDown);
  fixture.Go(Button::kDown);
  const std::string where = fixture.Where();
  ASSERT_NE(fixture.viewer->First().into, 0U) << where;
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  ASSERT_EQ(fixture.LeftAt("book"), where);
  fixture.StartAgain();
  EXPECT_EQ(fixture.Where(), where);
}

TEST(BookViewer, SavesThePageShownBeforeItSleeps) {
  Fixture fixture;
  fixture.Book("book", {Short(30)});
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kDown);
  // At once, before enough time has passed for the viewer to save its place.
  fixture.viewer->Sleep();
  fixture.Settle();
  ASSERT_EQ(fixture.viewer->CurrentState(), State::kAsleep);
  EXPECT_EQ(fixture.LeftAt("book"), "chapter 1 at 9+0");

  // With a page under way, the viewer shows it first and saves its place.
  Fixture under;
  under.Book("book", {Short(30)});
  under.Start();
  under.Settle();
  under.Press(Button::kDown);
  under.viewer->Tick();
  under.viewer->Sleep();
  under.Settle();
  ASSERT_EQ(under.viewer->CurrentState(), State::kAsleep);
  EXPECT_EQ(under.viewer->Shown(), 2U);
  EXPECT_EQ(under.LeftAt("book"), "chapter 1 at 9+0");
}

TEST(BookViewer, OpensABookFromItsStartWhenTheSavedPlaceBelongsToAnotherEpub) {
  Fixture fixture;
  fixture.Book("book", {Short(30)});
  const bn::epub::BundleBook about = fixture.AboutOf("book");
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kDown);
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  const std::expected<SavedPlace, bn::epub::PlaceStatus> left = fixture.Left("book");
  ASSERT_TRUE(left.has_value());
  SavedPlace place = *left;
  EXPECT_EQ(place.epubBytes, about.epubBytes);
  EXPECT_EQ(place.epubModified, about.epubModified);
  EXPECT_EQ(place.epubDirectoryChecksum, about.epubDirectoryChecksum);

  // The bundle is rebuilt from another EPUB of the same name.
  fixture.Stop();
  fixture.storage.Put(Fixture::EpubOf("book"), bn::test::Epub(bn::test::BookOfChapters(1, 1, "yy")));
  fixture.Book("book", {Short(30)});
  ASSERT_NE(fixture.AboutOf("book").epubDirectoryChecksum, about.epubDirectoryChecksum);
  fixture.StartAgain();
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
  EXPECT_TRUE(fixture.Said("book: the saved place is not in this bundle's EPUB; the viewer opens it from its start"))
      << fixture.AllLines();

  // A file that holds no place: the book opens from its start, and the viewer
  // logs nothing.
  fixture.Stop();
  fixture.storage.Put(Fixture::PlaceOf("book"), std::vector<std::uint8_t>(1024, 0x33));
  fixture.StartAgain();
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
  EXPECT_FALSE(fixture.Said("left")) << fixture.AllLines();

  // A chapter that the book does not have.
  fixture.Stop();
  bn::epub::PlaceTheBook(fixture.AboutOf("book"), place);
  place.chapter = 1;
  bn::epub::PlaceFile file(fixture.storage);
  ASSERT_EQ(file.Write(Fixture::PlaceOf("book"), place), bn::epub::PlaceStatus::kOk);
  fixture.StartAgain();
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
  EXPECT_TRUE(fixture.Said("book: the saved place is not in this bundle's EPUB; the viewer opens it from its start"));
}

TEST(BookViewer, FindsTheSavedPlaceByItsPositionInTheSourceUnderOtherTextRules) {
  Fixture fixture;
  // Paragraphs 100 bytes apart in the source; the tenth begins at 1,000.
  fixture.Book("book", {Short(30)});
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kDown);
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  ASSERT_EQ(fixture.LeftAt("book"), "chapter 1 at 9+0");

  // The place was saved under the rules before the importer's, and the bundle
  // has been made again since, under the importer's rules, which make two
  // blocks of the first paragraph. Every block after it is one further on,
  // and began at the same place in the source.
  fixture.Stop();
  const std::expected<SavedPlace, bn::epub::PlaceStatus> saved = fixture.Left("book");
  ASSERT_TRUE(saved.has_value());
  SavedPlace older = *saved;
  ASSERT_EQ(older.textRules, bn::epub::kImportTextRules);
  older.textRules = static_cast<std::uint16_t>(bn::epub::kImportTextRules - 1);
  bn::epub::PlaceFile file(fixture.storage);
  ASSERT_EQ(file.Write(Fixture::PlaceOf("book"), older), bn::epub::PlaceStatus::kOk);
  BookChapter chapter = Short(31);
  for (std::size_t block = 0; block < chapter.blocks.size(); ++block) {
    chapter.blocks[block].source =
        block < 2 ? static_cast<std::uint32_t>(100 + (50 * block)) : static_cast<std::uint32_t>(100 * block);
  }
  fixture.Book("book", {chapter});
  fixture.StartAgain();
  EXPECT_EQ(fixture.Where(), "chapter 1 at 10+0");
  EXPECT_TRUE(
      fixture.Said("book: where it was left: chapter 1 at 9+0, imported under other text rules, so the finder finds "
                   "it by where it began in the source (1000)"))
      << fixture.AllLines();
  // And the viewer saves the place again as it is under these rules.
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  const std::expected<SavedPlace, bn::epub::PlaceStatus> left = fixture.Left("book");
  ASSERT_TRUE(left.has_value());
  SavedPlace place = *left;
  EXPECT_EQ(place.textRules, bn::epub::kImportTextRules);
  EXPECT_EQ(place.block, 10U);
  EXPECT_EQ(place.source, 1000U);

  // Under the same rules, the viewer uses the block as it is, wherever the
  // place states that it began in the source.
  fixture.Stop();
  place.source = 5;
  place.block = 20;
  ASSERT_EQ(file.Write(Fixture::PlaceOf("book"), place), bn::epub::PlaceStatus::kOk);
  fixture.StartAgain();
  EXPECT_EQ(fixture.Where(), "chapter 1 at 20+0");
}

// A word of four letters that no other number has.
std::string WordFor(std::size_t number) {
  std::string word;
  for (int letter = 0; letter < 4; ++letter) {
    word += static_cast<char>('a' + static_cast<int>(number % 4));
    number /= 4;
  }
  return word;
}

// A book of one chapter: a paragraph of the class `note` before each of
// `paragraphs` paragraphs of one word, and after them one of 200 words, with
// another before it. Its style sheet declares the class's `visibility` as
// `visibility`.
std::vector<bn::test::BookFile> BookWithNotes(const std::string& visibility, std::size_t paragraphs) {
  std::vector<bn::test::BookFile> files = bn::test::BookOfChapters(1, 0);
  std::string body;
  for (std::size_t paragraph = 0; paragraph < paragraphs; ++paragraph) {
    body += "<p class=\"note\">xx</p>\n<p>" + WordFor(paragraph) + "</p>\n";
  }
  body += "<p class=\"note\">xx</p>\n<p>";
  for (std::size_t word = 0; word < 200; ++word) {
    body += WordFor(word) + " ";
  }
  body += "</p>\n";
  std::string& document = files.back().contents;
  document.insert(document.find("</head>"), "<style>.note { visibility: " + visibility + " }</style>");
  document.insert(document.find("</body>"), body);
  return files;
}

TEST(BookViewer, OpensABookAtTheSameWordsAfterTextThatItHidesGoesFromItsChapter) {
  // Where the place is: at the start of a paragraph, and inside a long one.
  for (const std::size_t paragraphs : {std::size_t{20}, std::size_t{0}}) {
    Fixture fixture;
    const std::string epub = Fixture::EpubOf("book");
    // The first line of the page: which characters it has, from the left.
    const auto firstLine = [&fixture] {
      const std::span<const BookViewer::Placed> glyphs = fixture.viewer->Glyphs();
      return glyphs.empty() ? std::vector<std::uint32_t>{}
                            : fixture.PicturesAt(std::ranges::min_element(glyphs, {}, &BookViewer::Placed::y)->y);
    };

    // The importer drops a visibility that is no value of the property, so it
    // imports the notes as it did under the rules that did not read it. The
    // place is saved in that chapter.
    fixture.storage.Put(epub, bn::test::Epub(BookWithNotes("normal", paragraphs)));
    fixture.EpubBook("book", epub, 1, 0, {0});
    fixture.Start();
    fixture.Settle();
    // To a page that begins with a paragraph that stays: every other one is
    // a note, so a page or two further on.
    fixture.Go(Button::kDown);
    for (int page = 0; page < 3 && fixture.viewer->First().block % 2 == 0; ++page) {
      fixture.Go(Button::kDown);
    }
    fixture.Wait(BookViewer::kSaveAfterUs + 1000);
    const std::vector<std::uint32_t> words = firstLine();
    const bn::layout::ChapterPlace shown = fixture.viewer->First();
    std::expected<SavedPlace, bn::epub::PlaceStatus> place = fixture.Left("book");
    if (!place) {
      FAIL() << "no place was saved";
    }
    ASSERT_EQ(place->block, shown.block);
    ASSERT_GE(words.size(), 4U);
    // Each paragraph shown follows one that the book hides.
    ASSERT_EQ(place->block % 2, 1U);
    ASSERT_EQ(place->into != 0, paragraphs == 0);

    // The same book, at every byte the same but for the word that hides the
    // notes, with a bundle made under the rules before the importer's.
    fixture.Stop();
    fixture.storage.Put(epub, bn::test::Epub(BookWithNotes("hidden", paragraphs)));
    bn::epub::BundleBook older = bn::test::MadeUnderTheImportersRules();
    older.textRules = static_cast<std::uint16_t>(bn::epub::kImportTextRules - 1);
    fixture.Book("book", {Short(2)}, 700, older);
    bn::epub::PlaceTheBook(fixture.AboutOf("book"), *place);
    place->textRules = older.textRules;
    bn::epub::PlaceFile file(fixture.storage);
    ASSERT_EQ(file.Write(Fixture::PlaceOf("book"), *place), bn::epub::PlaceStatus::kOk);
    fixture.StartAgain();

    EXPECT_EQ(fixture.viewer->ChaptersImported(), 1U) << fixture.AllLines();
    EXPECT_EQ(firstLine(), words) << fixture.AllLines();
    // Half of the blocks before the place are gone.
    EXPECT_EQ(fixture.viewer->First().block, place->block / 2);
    EXPECT_EQ(fixture.viewer->First().into, place->into);
  }
}

TEST(BookViewer, OpensTheNextChapterWhenTheOneItWasLeftInNowHasNothing) {
  Fixture fixture;
  fixture.Book("book", {Short(5), Short(30), Short(5)});
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kRight);
  fixture.Go(Button::kDown);
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  ASSERT_EQ(fixture.LeftAt("book"), "chapter 2 at 9+0");
  fixture.Stop();
  fixture.Book("book", {Short(5), {.imported = true, .blocks = {}}, Short(5)});
  fixture.StartAgain();
  EXPECT_EQ(fixture.Where(), "chapter 3 at 0+0");
}

TEST(BookViewer, OpensABookAtItsStartWhenNothingFromWhereItWasLeftHasAnythingToShow) {
  Fixture fixture;
  fixture.Book("book", {Short(5), Short(30), Short(5)});
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kRight);
  fixture.Go(Button::kDown);
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  ASSERT_EQ(fixture.LeftAt("book"), "chapter 2 at 9+0");
  fixture.Stop();
  // The book made again, with nothing in the chapter where it was left or in
  // the chapter after it.
  fixture.Book("book", {Short(5), {.imported = true, .blocks = {}}, {.imported = true, .blocks = {}}});
  fixture.StartAgain();
  EXPECT_TRUE(fixture.viewer->HasPage());
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
  EXPECT_TRUE(fixture.Said("book: nothing to show from where it was left: the viewer opens it at its start"))
      << fixture.AllLines();
  // The place saved next is the page shown.
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  EXPECT_EQ(fixture.LeftAt("book"), "chapter 1 at 0+0");

  // A book with nothing in any chapter still has its note, and the viewer
  // looks once only.
  fixture.Stop();
  fixture.Book("book",
               {{.imported = true, .blocks = {}}, {.imported = true, .blocks = {}}, {.imported = true, .blocks = {}}});
  SavedPlace place{.chapter = 1, .block = 9, .source = 1000};
  bn::epub::PlaceTheBook(fixture.AboutOf("book"), place);
  bn::epub::PlaceFile file(fixture.storage);
  ASSERT_EQ(file.Write(Fixture::PlaceOf("book"), place), bn::epub::PlaceStatus::kOk);
  fixture.StartAgain();
  EXPECT_FALSE(fixture.viewer->HasPage());
  EXPECT_EQ(fixture.viewer->WhyNotOpened(), BookViewer::NotOpened::kNothingToShow);
}

TEST(BookViewer, NeitherReadsNorSavesAPlaceOnATour) {
  Fixture fixture;
  fixture.Book("a", {Short(30), Short(30)});
  ASSERT_EQ(bn::core::MakeDirectories(fixture.storage, bn::reader::kPlaceFolder), bn::core::StorageStatus::kOk);
  // The place is this book's, so the viewer would open the book there if this
  // were not a tour.
  SavedPlace place{.chapter = 1, .block = 9, .source = 1000};
  bn::epub::PlaceTheBook(fixture.AboutOf("a"), place);
  bn::epub::PlaceFile file(fixture.storage);
  ASSERT_EQ(file.Write(Fixture::PlaceOf("a"), place), bn::epub::PlaceStatus::kOk);
  const int writes = fixture.storage.writes;
  fixture.tour = true;
  fixture.Start();
  fixture.Settle();
  ASSERT_TRUE(fixture.viewer->TourDone());
  EXPECT_EQ(fixture.PagesSaid().front(), "chapter 1 at 0+0");
  fixture.Wait(BookViewer::kSaveAfterUs * 4);
  EXPECT_EQ(fixture.storage.writes, writes);
  EXPECT_EQ(fixture.viewer->PlacesSaved(), 0U);
  EXPECT_EQ(fixture.LeftAt("a"), "chapter 2 at 9+0");
}

TEST(BookViewer, KeepsWorkingWhenItCannotSaveAPlace) {
  Fixture fixture;
  fixture.Book("book", {Short(30)});
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kDown);
  fixture.storage.failWrites = bn::core::StorageStatus::kNoSpace;
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  EXPECT_TRUE(fixture.Said("book: the shelf could not save its place (store failed, ")) << fixture.AllLines();
  EXPECT_EQ(fixture.viewer->CurrentState(), State::kReady);
  EXPECT_EQ(fixture.viewer->PlacesSaved(), 0U);
  fixture.storage.failWrites = bn::core::StorageStatus::kOk;
  fixture.Go(Button::kDown);
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  EXPECT_EQ(fixture.LeftAt("book"), "chapter 1 at 18+0");
}

TEST(BookViewer, SavesAPlaceThatTheCardFailedToStoreBeforeItSleeps) {
  Fixture fixture;
  fixture.Book("book", {Short(30)});
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kDown);
  fixture.storage.failWriteAfter = 0;
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  ASSERT_EQ(fixture.storage.writesFailed, 1);
  ASSERT_TRUE(fixture.Said("book: the shelf could not save its place (store failed, ")) << fixture.AllLines();
  ASSERT_EQ(fixture.viewer->PlacesSaved(), 0U);
  // Nothing keeps the device awake for it, and nothing writes it again while
  // the page rests.
  const int writes = fixture.storage.writes;
  fixture.Wait(10 * BookViewer::kSaveAfterUs);
  EXPECT_FALSE(fixture.viewer->WorkWaiting());
  EXPECT_EQ(fixture.storage.writes, writes);
  EXPECT_EQ(fixture.LeftAt("book"), "nowhere");
  fixture.viewer->Sleep();
  fixture.Settle();
  ASSERT_EQ(fixture.viewer->CurrentState(), State::kAsleep);
  EXPECT_EQ(fixture.LeftAt("book"), "chapter 1 at 9+0") << fixture.AllLines();
}

TEST(BookViewer, SleepsWhereTheCardStoresNoPlace) {
  Fixture fixture;
  fixture.Book("book", {Short(30)});
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kDown);
  fixture.storage.failWrites = bn::core::StorageStatus::kFailed;
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  fixture.viewer->Sleep();
  fixture.Settle();
  EXPECT_EQ(fixture.viewer->CurrentState(), State::kAsleep);
  EXPECT_EQ(fixture.viewer->PlacesSaved(), 0U);
  // Once when it was due, and once for sleep.
  EXPECT_EQ(fixture.LinesThatBegin("book: the shelf could not save its place (store failed, ").size(), 2U)
      << fixture.AllLines();
}

// ---- The page before, as it was shown ----

// Where each of the page's glyphs was placed, and what it is.
std::vector<std::array<int, 5>> PlacedOf(const Fixture& fixture) {
  std::vector<std::array<int, 5>> placed;
  for (const BookViewer::Placed& glyph : fixture.viewer->Glyphs()) {
    placed.push_back({glyph.x, glyph.y, glyph.width, glyph.height, static_cast<int>(glyph.picture)});
  }
  return placed;
}

TEST(BookViewer, GoesBackToThePageShownBeforeRatherThanOneFilledUpAnew) {
  Fixture fixture;
  fixture.Book("book", {EndsEarly()});
  fixture.Start();
  fixture.Settle();
  // Down through the chapter, keeping each page as it was shown. The second
  // page is four lines, because the block kept together does not fit below.
  std::vector<std::string> where = {fixture.Where()};
  std::vector<std::vector<std::array<int, 5>>> glyphs = {PlacedOf(fixture)};
  for (int page = 0; page < 3; ++page) {
    fixture.Go(Button::kDown);
    where.push_back(fixture.Where());
    glyphs.push_back(PlacedOf(fixture));
  }
  ASSERT_EQ(where, (std::vector<std::string>{"chapter 1 at 0+0", "chapter 1 at 9+0", "chapter 1 at 13+0",
                                             "chapter 1 at 17+0"}));
  // Back up through them, each as it was, and each page's log line reports it.
  // Filled up anew, the page above that block would be nine lines from 4+0.
  for (std::size_t page = where.size() - 1; page-- > 0;) {
    fixture.Go(Button::kUp);
    EXPECT_EQ(fixture.Where(), where[page]);
    EXPECT_EQ(PlacedOf(fixture), glyphs[page]) << where[page];
  }
  // And down again, the same pages.
  for (std::size_t page = 1; page < where.size(); ++page) {
    fixture.Go(Button::kDown);
    EXPECT_EQ(fixture.Where(), where[page]);
    EXPECT_EQ(PlacedOf(fixture), glyphs[page]) << where[page];
  }
  const std::vector<std::string> pages = fixture.LinesThatBegin("book: chapter 1 at ");
  ASSERT_EQ(pages.size(), 10U) << fixture.AllLines();
  for (std::size_t page = 0; page < pages.size(); ++page) {
    const bool up = page >= 4 && page < 7;
    EXPECT_EQ(pages[page].find(" (as it was shown), drawn ") != std::string::npos, up) << pages[page];
  }
  for (const std::string& line : fixture.Lines()) {
    EXPECT_LT(line.size(), bn::core::kMaxTextLength) << line;
  }
}

TEST(BookViewer, FillsUpThePageBeforeTheFirstPageShownAndShowsThatPageAgainAsItWas) {
  Fixture fixture;
  fixture.Book("book", {EndsEarly()});
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kDown);
  fixture.Go(Button::kDown);
  ASSERT_EQ(fixture.Where(), "chapter 1 at 13+0");
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  // Started again at its place: no page before it has been shown, so the viewer
  // fills up the page above, nine lines from 4+0.
  fixture.StartAgain();
  ASSERT_EQ(fixture.Where(), "chapter 1 at 13+0");
  fixture.Go(Button::kUp);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 4+0");
  EXPECT_EQ(fixture.viewer->Lines().size(), 9U);
  EXPECT_FALSE(fixture.Said("(as it was shown)"));
  const std::vector<std::array<int, 5>> filled = PlacedOf(fixture);
  // Down, and back to it: the page as it was shown, which was filled up.
  fixture.Go(Button::kDown);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 13+0");
  fixture.Go(Button::kUp);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 4+0");
  EXPECT_EQ(PlacedOf(fixture), filled);
  EXPECT_TRUE(fixture.Said("(as it was shown)"));
}

TEST(BookViewer, ShowsTheLastPageOfTheChapterBeforeAsItWasShown) {
  Fixture fixture;
  // A chapter of a page of nine lines and one of two, and another chapter.
  fixture.Book("book", {Short(11), Short(30)});
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kDown);
  ASSERT_EQ(fixture.Where(), "chapter 1 at 9+0");
  fixture.Go(Button::kDown);
  ASSERT_EQ(fixture.Where(), "chapter 2 at 0+0");
  // Back: the page of two lines, not one filled up to nine from 2+0.
  fixture.Go(Button::kUp);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 9+0");
  EXPECT_EQ(fixture.viewer->Lines().size(), 2U);
  fixture.Go(Button::kDown);
  ASSERT_EQ(fixture.Where(), "chapter 2 at 0+0");
  fixture.Wait(BookViewer::kSaveAfterUs + 1000);
  // Started again there, the viewer fills up the previous chapter's last page.
  fixture.StartAgain();
  fixture.Settle();
  ASSERT_EQ(fixture.Where(), "chapter 2 at 0+0");
  fixture.Go(Button::kUp);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 2+0");
  EXPECT_EQ(fixture.viewer->Lines().size(), 9U);
}

TEST(BookViewer, GoesBackToTheNoteOfACutShortChapterAndThenToItsLastPageAsItWasShown) {
  Fixture fixture;
  fixture.Book("book", {CutShort(11, ImportReason::kNoMemory), Short(30)});
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kDown);
  ASSERT_EQ(fixture.Where(), "chapter 1 at 9+0");
  fixture.Go(Button::kDown);
  ASSERT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kCutShort);
  fixture.Go(Button::kDown);
  ASSERT_EQ(fixture.Where(), "chapter 2 at 0+0");
  // Back: the note, which the chapter's last page shown does not end.
  fixture.Go(Button::kUp);
  EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kCutShort);
  // And back from the note: that page, of two lines, as it was shown.
  fixture.Go(Button::kUp);
  EXPECT_EQ(fixture.viewer->PageNote(), BookViewer::Note::kNone);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 9+0");
  EXPECT_EQ(fixture.viewer->Lines().size(), 2U);
  EXPECT_TRUE(fixture.Said("(as it was shown)"));
}

TEST(BookViewer, ForgetsThePagesShownWhenTheSizeChanges) {
  Fixture fixture;
  fixture.Book("book", {EndsEarly()});
  fixture.Start();
  fixture.Settle();
  fixture.Go(Button::kDown);
  fixture.Go(Button::kDown);
  ASSERT_EQ(fixture.Where(), "chapter 1 at 13+0");
  // Another size and back: the page about the same place, and the viewer has
  // forgotten the pages shown in the size before.
  ASSERT_TRUE(fixture.ChooseText("Size", "Small"));
  ASSERT_TRUE(fixture.ChooseText("Size", "Large"));
  ASSERT_EQ(fixture.Where(), "chapter 1 at 13+0");
  fixture.Go(Button::kUp);
  EXPECT_EQ(fixture.Where(), "chapter 1 at 4+0");
  EXPECT_FALSE(fixture.Said("(as it was shown)"));
}

TEST(BookViewer, KeepsTheLastPagesShownEachOnce) {
  Fixture fixture;
  fixture.Book("book", {Short(400)});
  fixture.Start();
  fixture.Settle();
  // Forty pages down, and forty back: each page back is as it was shown, as far
  // as the kept pages reach, and going back does not use them up.
  for (int page = 0; page < 40; ++page) {
    fixture.Go(Button::kDown);
  }
  ASSERT_EQ(fixture.Where(), "chapter 1 at 360+0");
  for (int page = 0; page < 40; ++page) {
    fixture.Go(Button::kUp);
  }
  EXPECT_EQ(fixture.Where(), "chapter 1 at 0+0");
  const std::vector<std::string> pages = fixture.LinesThatBegin("book: chapter 1 at ");
  const auto asShown = std::ranges::count_if(
      pages, [](const std::string& line) { return line.find(" (as it was shown)") != std::string::npos; });
  EXPECT_EQ(asShown, static_cast<std::ptrdiff_t>(BookViewer::kPagesRemembered - 1)) << fixture.AllLines();
}

}  // namespace
