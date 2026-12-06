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
#include "epub/place_file.h"
#include "storage_fakes.h"
#include "stream_fakes.h"
#include "trace_fakes.h"

namespace {

using bn::layout::ChapterPlace;
using bn::reader::BookShelf;
using bn::test::BookChapter;
using bn::test::BookParagraph;

// A clock that moves on a little every time it is read.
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

  // A new shelf over the card, as at a new start.
  void NewShelf() { shelf = std::make_unique<BookShelf>(storage, clock, stream); }

  // Opens book `index` of the shelf: true if it opened.
  bool Open(std::size_t index) const {
    if (!shelf->BeginOpen(index).empty()) {
      return false;
    }
    while (shelf->OpenStep()) {
    }
    return shelf->Opened();
  }

  bn::test::FakeStorage storage;
  SteppingClock clock;
  bn::test::TraceFixture<64> trace;
  bn::test::FakeSink sink;
  bn::core::TraceStream stream{trace.tracer, sink};
  std::unique_ptr<BookShelf> shelf = std::make_unique<BookShelf>(storage, clock, stream);
};

TEST(BookShelf, ListsTheBooksInTheOrderOfTheirNamesAndPassesOverHiddenFilesAndEpubs) {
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

TEST(BookShelf, OpensABookAndReadsItsChaptersAndItsLanguage) {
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
  // Another book, whatever was open closed.
  ASSERT_TRUE(fixture.Open(1));
  EXPECT_EQ(fixture.shelf->Name(), "b.bundle");
  EXPECT_EQ(fixture.shelf->Language(), "");
}

TEST(BookShelf, OpensNoBookOfAFileThatIsNoBundle) {
  Fixture fixture;
  fixture.storage.Put("/pages/a.bundle", std::vector<std::uint8_t>(8192, 0x5A));
  fixture.shelf->List();

  EXPECT_FALSE(fixture.Open(0));
  EXPECT_EQ(fixture.shelf->Chapters(), 0U);
}

TEST(BookShelf, SavesThePlaceKeptOnceAndReadsItBackAtTheNextStart) {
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
  // The same place again is not written again.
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
  // Read as it was saved, it is not saved again.
  fixture.shelf->KeepPlace(1, ChapterPlace{.block = 3, .into = 5}, 300);
  fixture.shelf->SavePlace();
  EXPECT_EQ(fixture.shelf->PlacesSaved(), 0U);
}

TEST(BookShelf, DoesNotOpenABookAtAPlaceThatIsNotOneOfIt) {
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
