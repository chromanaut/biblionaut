#include "reader/book_shelf.h"

#include <gtest/gtest.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "bundle_builder.h"
#include "core/storage.h"
#include "core/trace_stream.h"
#include "epub/bundle.h"
#include "epub/memory_budget.h"
#include "epub/place_file.h"
#include "reader/book_importer.h"
#include "storage_fakes.h"
#include "stream_fakes.h"
#include "test_books.h"
#include "trace_fakes.h"

namespace {

using bn::layout::ChapterPlace;
using bn::reader::BookShelf;
using Remake = BookShelf::Remake;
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

// A card with /pages on it, and a shelf over it.
struct Fixture {
  Fixture() {
    EXPECT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
    EXPECT_EQ(storage.MakeDirectory("/pages"), bn::core::StorageStatus::kOk);
  }

  // A bundle of two chapters at `path`, in `language`.
  void Book(const std::string& path, std::string_view language = {}) {
    BookChapter chapter;
    chapter.blocks.push_back(BookParagraph("abcd"));
    ASSERT_TRUE(bn::test::WriteBundle(storage, path, {chapter, chapter}, 700, {}, {}, language));
  }

  // Writes the EPUB of a book of two chapters at `epub`, and has the book
  // importer build its bundle at `bundle`.
  void EpubBook(const std::string& epub, const std::string& bundle) {
    storage.Put(epub, bn::test::Epub(bn::test::BookOfChapters(2, 3)));
    bn::reader::BookImporter importer(storage, bn::epub::kBudgetWithoutPsram);
    ASSERT_TRUE(importer.OpenBook(epub));
    while (importer.Step()) {
    }
    ASSERT_TRUE(importer.BeginBundle(bundle, 0, "a test"));
    while (importer.Step()) {
    }
    ASSERT_EQ(importer.CurrentState(), bn::reader::BookImporter::State::kBookOpen);
  }

  // A new shelf over the card, as at a new start.
  void NewShelf() { shelf = std::make_unique<BookShelf>(storage, clock, stream); }

  // Opens book `index` of the shelf, and returns whether it opened.
  bool Open(std::size_t index) const {
    if (!shelf->BeginOpen(index).empty()) {
      return false;
    }
    while (shelf->OpenStep()) {
    }
    return shelf->Opened();
  }

  // Every line that the shelf has logged.
  std::string Log() const {
    std::string log;
    for (const bn::test::StreamItem& item : bn::test::ParseStream(sink.received)) {
      if (item.isFrame && item.type == bn::core::FrameType::kText) {
        log.append(item.Text()).append("\n");
      }
    }
    return log;
  }

  bn::test::FakeStorage storage;
  SteppingClock clock;
  bn::test::TraceFixture<64> trace;
  bn::test::FakeSink sink;
  bn::core::TraceStream stream{trace.tracer, sink};
  std::unique_ptr<BookShelf> shelf = std::make_unique<BookShelf>(storage, clock, stream);
};

TEST(BookShelf, KeepsThePlaceOfABookWhoseNameIsTooLongForThePlacesFolder) {
  // Two bundles whose names are 248 bytes, the longest that the folder of
  // books holds, and differ only in their last letter. Each name is of
  // two-byte characters, so a cut at a fixed byte could fall inside one.
  std::string stem;
  while (stem.size() < 240) {
    stem += "\xC3\xA9";  // U+00E9.
  }
  const std::string first = stem + "a.bundle";
  const std::string second = stem + "b.bundle";
  ASSERT_EQ(first.size(), 248U);
  Fixture fixture;
  fixture.Book("/pages/" + first);
  fixture.Book("/pages/" + second);
  fixture.shelf->List();
  ASSERT_EQ(fixture.shelf->Names().size(), 2U);

  ASSERT_TRUE(fixture.Open(0));
  EXPECT_FALSE(fixture.shelf->NameTooLong());
  EXPECT_FALSE(fixture.shelf->ReadPlace());
  fixture.shelf->KeepPlace(1, ChapterPlace{.block = 3, .into = 0}, 40);
  fixture.shelf->SavePlace();
  ASSERT_TRUE(fixture.Open(1));
  EXPECT_FALSE(fixture.shelf->ReadPlace());
  fixture.shelf->KeepPlace(0, ChapterPlace{.block = 7, .into = 0}, 90);
  fixture.shelf->SavePlace();

  // Each book has its own place, at a new start too.
  fixture.NewShelf();
  fixture.shelf->List();
  ASSERT_TRUE(fixture.Open(0));
  ASSERT_TRUE(fixture.shelf->ReadPlace());
  EXPECT_EQ(fixture.shelf->Left().chapter, 1U);
  EXPECT_EQ(fixture.shelf->Left().block, 3U);
  ASSERT_TRUE(fixture.Open(1));
  ASSERT_TRUE(fixture.shelf->ReadPlace());
  EXPECT_EQ(fixture.shelf->Left().chapter, 0U);
  EXPECT_EQ(fixture.shelf->Left().block, 7U);

  // The place files' names are whole characters of the books' names, a
  // tilde and eight digits, and their paths are ones that storage accepts.
  std::size_t places = 0;
  for (const auto& [path, entry] : fixture.storage.entries) {
    if (!path.starts_with("/pages/.places/")) {
      continue;
    }
    ++places;
    EXPECT_TRUE(bn::core::IsStoragePath(path)) << path.size();
    const std::string name = path.substr(15);
    ASSERT_GT(name.size(), 9U);
    const std::string beginning = name.substr(0, name.size() - 9);
    EXPECT_EQ(name[name.size() - 9], '~');
    EXPECT_EQ(beginning.size() % 2, 0U) << beginning.size();
    EXPECT_TRUE(first.starts_with(beginning));
  }
  EXPECT_EQ(places, 2U);
}

TEST(BookShelf, ReportsANameTooLongForItsBundle) {
  // An EPUB whose name is the longest that the folder of books holds: its
  // bundle's name, two bytes longer, is not.
  const std::string epub = std::string(243, 'n') + ".epub";
  ASSERT_EQ(epub.size(), 248U);
  Fixture fixture;
  fixture.storage.Put("/pages/" + epub, bn::test::Epub(bn::test::BookOfChapters(2, 3)));
  fixture.Book("/pages/short.bundle");
  fixture.shelf->List();
  ASSERT_EQ(fixture.shelf->Names().size(), 2U);
  EXPECT_FALSE(fixture.shelf->BeginOpen(0).empty());
  EXPECT_TRUE(fixture.shelf->NameTooLong());
  EXPECT_EQ(fixture.shelf->ToBeMade(), BookShelf::Remake::kNo);
  ASSERT_TRUE(fixture.Open(1));
  EXPECT_FALSE(fixture.shelf->NameTooLong());
}

TEST(BookShelf, ListsTheBooksInNameOrderAndSkipsHiddenFilesAndTheEpubsBesideThem) {
  Fixture fixture;
  fixture.storage.Put("/pages/b.bundle", {1});
  fixture.storage.Put("/pages/a.bundle", {1});
  fixture.storage.Put("/pages/._a.bundle", {1});
  fixture.storage.Put("/pages/a.epub", {1});
  fixture.storage.Put("/pages/B.EPUB", {1});
  fixture.storage.Put("/pages/.places/a.bundle", {1});
  ASSERT_EQ(fixture.storage.MakeDirectory("/pages/folder"), bn::core::StorageStatus::kOk);

  fixture.shelf->List();
  EXPECT_EQ(fixture.shelf->Names(), (std::vector<std::string>{"a.bundle", "b.bundle"}));
}

TEST(BookShelf, ListsAnEpubWithNoBundleBesideItAsTheBundleItWillHave) {
  Fixture fixture;
  fixture.storage.Put("/pages/a.bundle", {1});
  fixture.storage.Put("/pages/a.epub", {1});
  fixture.storage.Put("/pages/b.bundle", {1});
  fixture.storage.Put("/pages/B.EPUB", {1});
  fixture.storage.Put("/pages/c", {1});  // A bundle named after its book, with no extension.
  fixture.storage.Put("/pages/c.epub", {1});
  fixture.storage.Put("/pages/d.Epub", {1});
  fixture.storage.Put("/pages/._e.epub", {1});
  fixture.storage.Put("/pages/0.epub", {1});

  fixture.shelf->List();
  ASSERT_EQ(fixture.shelf->Names(), (std::vector<std::string>{"0.bundle", "a.bundle", "b.bundle", "c", "d.bundle"}));
  const std::vector<std::string> beside = {"/pages/0.epub", "/pages/a.epub", "/pages/B.EPUB", "/pages/c.epub",
                                           "/pages/d.Epub"};
  for (std::size_t book = 0; book < beside.size(); ++book) {
    static_cast<void>(fixture.shelf->BeginOpen(book));
    EXPECT_EQ(fixture.shelf->EpubBesidePath(), beside[book]) << book;
  }
  // The shelf reports that a book listed for its EPUB needs its bundle built,
  // and where.
  EXPECT_EQ(fixture.shelf->BeginOpen(4), "not found");
  EXPECT_EQ(fixture.shelf->ToBeMade(), Remake::kNoBundle);
  EXPECT_EQ(fixture.shelf->BundlePath(), "/pages/d.bundle");
  EXPECT_FALSE(fixture.shelf->Opened());
}

TEST(BookShelf, ListsNoMoreThanItsLimitOfBooksCountingBundlesAndEpubsTogether) {
  Fixture fixture;
  for (std::size_t i = 0; i < BookShelf::kMostBooks; ++i) {
    const std::string name = std::to_string(100 + i);
    fixture.storage.Put("/pages/" + name + ".bundle", {1});
    fixture.storage.Put("/pages/" + name + "x.epub", {1});
  }
  fixture.shelf->List();
  ASSERT_EQ(fixture.shelf->Names().size(), BookShelf::kMostBooks);
  EXPECT_EQ(fixture.shelf->Names()[0], "100.bundle");
  EXPECT_EQ(fixture.shelf->Names()[1], "100x.bundle");
}

TEST(BookShelf, ListsTheFirstBooksByNameWhateverOrderTheFolderListsThemIn) {
  // More bundles than the shelf lists, more EPUBs without bundles, and a
  // folder that lists them last name first, as a card may.
  std::vector<std::string> expected;
  Fixture fixture;
  for (std::size_t i = 0; i < BookShelf::kMostBooks + 20; ++i) {
    const std::string name = std::to_string(100 + i);
    fixture.storage.Put("/pages/" + name + ".bundle", {1});
    fixture.storage.Put("/pages/" + name + "x.epub", {1});
    expected.push_back(name + ".bundle");
    expected.push_back(name + "x.bundle");
  }
  std::sort(expected.begin(), expected.end());
  expected.resize(BookShelf::kMostBooks);

  for (const bool backwards : {false, true}) {
    fixture.storage.listBackwards = backwards;
    fixture.shelf->List();
    EXPECT_EQ(fixture.shelf->Names(), expected) << "listed backwards: " << backwards;
    // Each book listed for its EPUB still has that EPUB beside it.
    static_cast<void>(fixture.shelf->BeginOpen(1));
    EXPECT_EQ(fixture.shelf->EpubBesidePath(), "/pages/100x.epub") << "listed backwards: " << backwards;
    fixture.shelf->CloseBundle();
  }
  EXPECT_NE(fixture.Log().find("more books than the shelf lists"), std::string::npos) << fixture.Log();
}

TEST(BookShelf, KeepsTheEpubBesideEachBookItListsWhenAFolderHoldsMoreEpubs) {
  // "a.c100.epub" comes before "a.epub", but "a.bundle" before
  // "a.c100.bundle": the EPUBs beside the books listed are the first in the
  // order of their bundles' names, not of their own.
  Fixture fixture;
  fixture.storage.Put("/pages/a.bundle", {1});
  fixture.storage.Put("/pages/a.epub", {1});
  for (std::size_t i = 0; i < BookShelf::kMostBooks; ++i) {
    fixture.storage.Put("/pages/a.c" + std::to_string(100 + i) + ".epub", {1});
  }
  fixture.shelf->List();
  ASSERT_EQ(fixture.shelf->Names().size(), BookShelf::kMostBooks);
  ASSERT_EQ(fixture.shelf->Names()[0], "a.bundle");
  static_cast<void>(fixture.shelf->BeginOpen(0));
  EXPECT_EQ(fixture.shelf->EpubBesidePath(), "/pages/a.epub");
  fixture.shelf->CloseBundle();
  static_cast<void>(fixture.shelf->BeginOpen(1));
  EXPECT_EQ(fixture.shelf->EpubBesidePath(), "/pages/a.c100.epub");
  fixture.shelf->CloseBundle();
}

TEST(BookShelf, OpensABookAndReadsItsChapterCountAndLanguage) {
  Fixture fixture;
  fixture.Book("/pages/a.bundle", "fr");
  fixture.Book("/pages/b.bundle");
  fixture.shelf->List();

  ASSERT_TRUE(fixture.Open(0));
  EXPECT_EQ(fixture.shelf->Book(), 0U);
  EXPECT_EQ(fixture.shelf->Name(), "a.bundle");
  EXPECT_EQ(fixture.shelf->BundlePath(), "/pages/a.bundle");
  EXPECT_EQ(fixture.shelf->Chapters(), 2U);
  EXPECT_EQ(fixture.shelf->Language(), "fr");
  // Opening another book closes whatever was open.
  ASSERT_TRUE(fixture.Open(1));
  EXPECT_EQ(fixture.shelf->Name(), "b.bundle");
  EXPECT_EQ(fixture.shelf->Language(), "");
}

TEST(BookShelf, OpensNoBookFromAFileThatIsNotABundleAndReportsItMustBeRebuilt) {
  Fixture fixture;
  fixture.storage.Put("/pages/a.bundle", std::vector<std::uint8_t>(8192, 0x5A));
  fixture.Book("/pages/b.bundle");
  // A bundle of another version of the format.
  std::vector<std::uint8_t> bytes = fixture.storage.Contents("/pages/b.bundle");
  bytes[4] = static_cast<std::uint8_t>(bytes[4] + 1);
  fixture.storage.Put("/pages/b.bundle", bytes);
  fixture.shelf->List();

  EXPECT_FALSE(fixture.Open(0));
  EXPECT_EQ(fixture.shelf->Chapters(), 0U);
  EXPECT_EQ(fixture.shelf->ToBeMade(), Remake::kUnusable);
  EXPECT_EQ(fixture.shelf->Unusable(), bn::epub::BundleStatus::kNotBundle);
  EXPECT_FALSE(fixture.Open(1));
  EXPECT_EQ(fixture.shelf->ToBeMade(), Remake::kUnusable);
  EXPECT_EQ(fixture.shelf->Unusable(), bn::epub::BundleStatus::kOtherVersion);
  // The shelf has closed its file, so that the bundle can be rebuilt there.
  EXPECT_EQ(fixture.storage.OpenCount(), 0);
}

TEST(BookShelf, OpensABundleBuiltFromTheEpubBesideItAndReportsOneFromAnotherMustBeRebuilt) {
  Fixture fixture;
  fixture.EpubBook("/pages/a.epub", "/pages/a.bundle");
  fixture.shelf->List();
  ASSERT_TRUE(fixture.Open(0));
  EXPECT_EQ(fixture.shelf->ToBeMade(), Remake::kNo);
  EXPECT_EQ(fixture.storage.OpenCount(), 1);  // The bundle; the shelf checked the EPUB and closed it.

  // An EPUB of the same length with another directory: the same files in
  // another order.
  const std::vector<std::uint8_t> same = fixture.storage.Contents("/pages/a.epub");
  const std::vector<std::uint8_t> reordered = bn::test::Epub(bn::test::BookOfChapters(2, 3, "xx", true));
  ASSERT_EQ(reordered.size(), same.size());
  ASSERT_NE(reordered, same);
  // A file of the same length that is not a ZIP file at all, and an EPUB of
  // another length.
  const std::vector<std::vector<std::uint8_t>> others = {reordered, std::vector<std::uint8_t>(same.size(), 0x41),
                                                         bn::test::Epub(bn::test::BookOfChapters(3, 3))};
  for (std::size_t i = 0; i < others.size(); ++i) {
    fixture.storage.Put("/pages/a.epub", others[i]);
    EXPECT_FALSE(fixture.Open(0)) << i;
    EXPECT_EQ(fixture.shelf->ToBeMade(), Remake::kOtherEpub) << i;
    EXPECT_EQ(fixture.storage.OpenCount(), 0) << i;
  }

  // With no EPUB beside it, the shelf accepts the bundle as it is.
  ASSERT_EQ(fixture.storage.Remove("/pages/a.epub"), bn::core::StorageStatus::kOk);
  EXPECT_TRUE(fixture.Open(0));
  EXPECT_EQ(fixture.shelf->ToBeMade(), Remake::kNo);
}

TEST(BookShelf, ChecksTheEpubBesideABundleOnceEachTimeTheBookIsChosen) {
  Fixture fixture;
  fixture.EpubBook("/pages/a.epub", "/pages/a.bundle");
  fixture.shelf->List();
  ASSERT_TRUE(fixture.Open(0));
  // When the shelf reopens the bundle after something else wrote to the EPUB,
  // it does not check the EPUB again.
  fixture.storage.Put("/pages/a.epub", bn::test::Epub(bn::test::BookOfChapters(3, 3)));
  fixture.shelf->CloseBundle();
  ASSERT_TRUE(fixture.shelf->BeginReopen().empty());
  while (fixture.shelf->OpenStep()) {
  }
  EXPECT_TRUE(fixture.shelf->Opened());
  // When the book is chosen again, the shelf checks the EPUB.
  EXPECT_FALSE(fixture.Open(0));
  EXPECT_EQ(fixture.shelf->ToBeMade(), Remake::kOtherEpub);
}

TEST(BookShelf, SavesAKeptPlaceOnceAndReadsItBackAtTheNextStart) {
  Fixture fixture;
  fixture.Book("/pages/a.bundle");
  fixture.shelf->List();
  ASSERT_TRUE(fixture.Open(0));
  EXPECT_FALSE(fixture.shelf->ReadPlace());

  fixture.shelf->KeepPlace(1, ChapterPlace{.block = 3, .into = 5}, 300);
  EXPECT_TRUE(fixture.shelf->PlaceKept());
  fixture.shelf->SavePlace();
  EXPECT_FALSE(fixture.shelf->PlaceKept());
  EXPECT_EQ(fixture.shelf->PlacesSaved(), 1U);
  EXPECT_TRUE(fixture.storage.Has("/pages/.places/a.bundle"));
  // The shelf does not write the same place again.
  fixture.shelf->KeepPlace(1, ChapterPlace{.block = 3, .into = 5}, 300);
  fixture.shelf->SavePlace();
  EXPECT_EQ(fixture.shelf->PlacesSaved(), 1U);

  fixture.NewShelf();
  fixture.shelf->List();
  ASSERT_TRUE(fixture.Open(0));
  ASSERT_TRUE(fixture.shelf->ReadPlace());
  EXPECT_EQ(fixture.shelf->Left().chapter, 1U);
  EXPECT_EQ(fixture.shelf->Left().block, 3U);
  EXPECT_EQ(fixture.shelf->Left().into, 5U);
  EXPECT_EQ(fixture.shelf->Left().source, 300U);
  // The shelf does not save again a place that it read and that is unchanged.
  fixture.shelf->KeepPlace(1, ChapterPlace{.block = 3, .into = 5}, 300);
  fixture.shelf->SavePlace();
  EXPECT_EQ(fixture.shelf->PlacesSaved(), 0U);
}

TEST(BookShelf, DoesNotOpenABookAtAPlaceThatTheBookDoesNotHave) {
  Fixture fixture;
  fixture.Book("/pages/a.bundle");
  fixture.shelf->List();
  ASSERT_TRUE(fixture.Open(0));
  // A chapter past the book's last.
  bn::epub::SavedPlace place;
  bn::epub::PlaceTheBook(fixture.shelf->Bundle().Book(), place);
  place.chapter = 5;
  bn::epub::PlaceFile file(fixture.storage);
  ASSERT_EQ(fixture.storage.MakeDirectory(BookShelf::kPlaces), bn::core::StorageStatus::kOk);
  ASSERT_EQ(file.Write("/pages/.places/a.bundle", place), bn::epub::PlaceStatus::kOk);

  EXPECT_FALSE(fixture.shelf->ReadPlace());
}

TEST(BookShelf, ReadsAPlaceAgainWhenTheCardFailsToReadItOnce) {
  Fixture fixture;
  fixture.Book("/pages/a.bundle");
  fixture.shelf->List();
  ASSERT_TRUE(fixture.Open(0));
  fixture.shelf->KeepPlace(1, ChapterPlace{.block = 3, .into = 5}, 300);
  fixture.shelf->SavePlace();
  ASSERT_EQ(fixture.shelf->PlacesSaved(), 1U);

  fixture.NewShelf();
  fixture.shelf->List();
  ASSERT_TRUE(fixture.Open(0));
  fixture.storage.failReadAfter = 0;
  ASSERT_TRUE(fixture.shelf->ReadPlace());
  EXPECT_EQ(fixture.storage.readsFailed, 1);
  EXPECT_EQ(fixture.shelf->Left().chapter, 1U);
  EXPECT_EQ(fixture.shelf->Left().block, 3U);
}

TEST(BookShelf, SavesNoPlaceForTheFirstPageKeptAfterTheCardFailsToReadTheSavedPlace) {
  Fixture fixture;
  fixture.Book("/pages/a.bundle");
  fixture.shelf->List();
  ASSERT_TRUE(fixture.Open(0));
  fixture.shelf->KeepPlace(1, ChapterPlace{.block = 3, .into = 5}, 300);
  fixture.shelf->SavePlace();
  ASSERT_EQ(fixture.shelf->PlacesSaved(), 1U);

  fixture.NewShelf();
  fixture.shelf->List();
  ASSERT_TRUE(fixture.Open(0));
  fixture.storage.failReads = true;
  EXPECT_FALSE(fixture.shelf->ReadPlace());
  fixture.storage.failReads = false;
  // The page that the book opens at, at its start: the file keeps the place
  // that it holds.
  fixture.shelf->KeepPlace(0, ChapterPlace{}, 100);
  fixture.shelf->SavePlace();
  EXPECT_EQ(fixture.shelf->PlacesSaved(), 0U);
  bn::epub::PlaceFile file(fixture.storage);
  const std::expected<bn::epub::SavedPlace, bn::epub::PlaceStatus> held = file.Read("/pages/.places/a.bundle");
  ASSERT_TRUE(held.has_value());
  EXPECT_EQ(held->chapter, 1U);
  // The shelf saves the place of another page, and then the place of the
  // first page when the reader returns to it.
  fixture.shelf->KeepPlace(0, ChapterPlace{.block = 4, .into = 0}, 500);
  fixture.shelf->SavePlace();
  EXPECT_EQ(fixture.shelf->PlacesSaved(), 1U);
  fixture.shelf->KeepPlace(0, ChapterPlace{}, 100);
  fixture.shelf->SavePlace();
  EXPECT_EQ(fixture.shelf->PlacesSaved(), 2U);
}

TEST(BookShelf, ForgetsThePlaceKeptWhenAnotherBookIsOpened) {
  Fixture fixture;
  fixture.Book("/pages/a.bundle");
  fixture.Book("/pages/b.bundle");
  fixture.shelf->List();
  ASSERT_TRUE(fixture.Open(0));
  fixture.shelf->KeepPlace(0, ChapterPlace{}, 100);

  ASSERT_TRUE(fixture.Open(1));
  EXPECT_FALSE(fixture.shelf->PlaceKept());
  fixture.shelf->SavePlace();
  EXPECT_EQ(fixture.shelf->PlacesSaved(), 0U);
}

}  // namespace
