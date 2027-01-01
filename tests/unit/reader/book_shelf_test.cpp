#include "books/book_shelf.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <iterator>
#include <memory>
#include <random>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "books/book_importer.h"
#include "books/card_paths.h"
#include "books/listed_book.h"
#include "books/reading_order.h"
#include "books/work_policy.h"
#include "bundle_builder.h"
#include "clock_fakes.h"
#include "core/input.h"
#include "core/storage.h"
#include "core/trace_stream.h"
#include "epub/bundle.h"
#include "epub/chapter_import.h"
#include "epub/memory_budget.h"
#include "epub/place_file.h"
#include "input_fakes.h"
#include "picture_books.h"
#include "storage_fakes.h"
#include "stream_fakes.h"
#include "test_books.h"
#include "trace_fakes.h"

namespace {

using bn::layout::ChapterPlace;
using bn::reader::BookShelf;
using bn::reader::ListedBook;
using Remake = BookShelf::Remake;
using bn::test::BookChapter;
using bn::test::BookParagraph;
using bn::test::SteppingClock;

// Returns the length of the ZIP directory of `zip`, from its end record, or 0
// if it has no end record.
std::size_t DirectoryBytes(const std::vector<std::uint8_t>& zip) {
  for (std::size_t at = zip.size() >= 22 ? zip.size() - 22 : 0; at + 22 <= zip.size(); --at) {
    if (zip[at] == 0x50 && zip[at + 1] == 0x4B && zip[at + 2] == 0x05 && zip[at + 3] == 0x06) {
      return std::size_t{zip[at + 12]} | (std::size_t{zip[at + 13]} << 8U) | (std::size_t{zip[at + 14]} << 16U) |
             (std::size_t{zip[at + 15]} << 24U);
    }
    if (at == 0) {
      break;
    }
  }
  return 0;
}

// The paths of the bundle and of the saved place of the book `name`.
std::string BundleOf(const std::string& name) {
  return std::string(bn::reader::kBundleFolder) + "/" + bn::reader::BundleName("/books/" + name);
}
std::string PlaceOf(const std::string& name) {
  return std::string(bn::reader::kPlaceFolder) + "/" + bn::reader::BundleName("/books/" + name);
}

// A card with a books folder, and a shelf that uses it.
struct Fixture {
  Fixture() {
    EXPECT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
    EXPECT_EQ(storage.MakeDirectory("/books"), bn::core::StorageStatus::kOk);
    EXPECT_EQ(bn::core::MakeDirectories(storage, bn::reader::kBundleFolder), bn::core::StorageStatus::kOk);
  }

  // Writes the EPUB `name`, with `epubChapters` chapters, and a bundle of two
  // chapters that records this EPUB, `language`, and the import rules
  // `textRules` and `importer`.
  void Book(const std::string& name, std::string_view language = {}, std::size_t epubChapters = 2,
            std::uint16_t textRules = bn::epub::kImportTextRules, std::uint16_t importer = bn::epub::kImportVersion,
            const bn::test::BookTables& tables = {}) {
    storage.Put("/books/" + name, bn::test::Epub(bn::test::BookOfChapters(epubChapters, 3)));
    bn::epub::BundleBook about;
    std::vector<bn::epub::BundleFile> records;
    ASSERT_TRUE(bn::test::DescribeEpub(storage, "/books/" + name, {}, about, records));
    about.textRules = textRules;
    about.importer = importer;
    BookChapter chapter;
    chapter.blocks.push_back(BookParagraph("abcd"));
    ASSERT_TRUE(bn::test::WriteBundle(storage, BundleOf(name), {chapter, chapter}, 700, about, {}, language, tables));
  }

  // Writes the EPUB `name`, and makes its bundle with the book importer.
  void EpubBook(const std::string& name,
                const std::vector<bn::test::BookFile>& files = bn::test::BookOfChapters(2, 3)) {
    const std::string epub = "/books/" + name;
    storage.Put(epub, bn::test::Epub(files));
    bn::reader::BookImporter importer(storage, bn::epub::kBudgetWithoutPsram);
    ASSERT_TRUE(importer.OpenBook(epub));
    while (importer.Step()) {
    }
    ASSERT_TRUE(importer.BeginBundle(BundleOf(name), 0, "a test"));
    while (importer.Step()) {
    }
    ASSERT_EQ(importer.CurrentState(), bn::reader::BookImporter::State::kBookOpen);
  }

  // Replaces the shelf with a new one, as a restart does.
  void NewShelf() { shelf = std::make_unique<BookShelf>(storage, clock, stream); }

  // Lists the books for `window`, and copies their names to `names`.
  bn::core::StorageStatus List(const BookShelf::Window& window = {.after = BookShelf::kMostListed},
                               const bn::reader::ReadingOrder* order = nullptr) {
    shelf->BeginList(window, order);
    for (;;) {
      if (const auto status = shelf->ListStep()) {
        names.clear();
        std::ranges::transform(shelf->Listed(), std::back_inserter(names), &ListedBook::name);
        return *status;
      }
    }
  }

  // Opens book `index` of `names`. Returns whether it opened.
  bool Open(std::size_t index) const {
    if (!shelf->BeginOpen(names[index]).empty()) {
      return false;
    }
    while (shelf->OpenStep()) {
    }
    return shelf->Opened();
  }

  // Returns every line that the shelf has logged.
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
  std::vector<std::string> names;
};

// Returns a number below `bound`, in a type that is the same with every
// standard library.
std::size_t Below(std::mt19937& random, std::size_t bound) { return random() % bound; }

TEST(BookShelf, KeepsThePlaceOfEachOfTwoBooksWithLongNamesThatBeginAlike) {
  // Two names of 248 bytes, the longest that a path in the books folder can
  // hold, that differ only in the last letter before .epub. All the characters
  // before that letter have two bytes, so a cut at a fixed byte could split a
  // character.
  std::string stem;
  while (stem.size() < 242) {
    stem += "\xC3\xA9";  // U+00E9.
  }
  const std::string first = stem + "a.epub";
  const std::string second = stem + "b.epub";
  ASSERT_EQ(first.size(), 248U);
  Fixture fixture;
  fixture.Book(first);
  fixture.Book(second);
  fixture.List();
  ASSERT_EQ(fixture.names.size(), 2U);

  ASSERT_TRUE(fixture.Open(0));
  EXPECT_FALSE(fixture.shelf->NameTooLong());
  EXPECT_FALSE(fixture.shelf->ReadPlace());
  fixture.shelf->KeepPlace(1, ChapterPlace{.block = 3, .into = 0}, 40);
  fixture.shelf->SavePlace();
  ASSERT_TRUE(fixture.Open(1));
  EXPECT_FALSE(fixture.shelf->ReadPlace());
  fixture.shelf->KeepPlace(0, ChapterPlace{.block = 7, .into = 0}, 90);
  fixture.shelf->SavePlace();

  // The shelf keeps both places after a restart.
  fixture.NewShelf();
  fixture.List();
  ASSERT_TRUE(fixture.Open(0));
  ASSERT_TRUE(fixture.shelf->ReadPlace());
  EXPECT_EQ(fixture.shelf->Left().chapter, 1U);
  EXPECT_EQ(fixture.shelf->Left().block, 3U);
  ASSERT_TRUE(fixture.Open(1));
  ASSERT_TRUE(fixture.shelf->ReadPlace());
  EXPECT_EQ(fixture.shelf->Left().chapter, 0U);
  EXPECT_EQ(fixture.shelf->Left().block, 7U);

  // The files of the places have the bundles' names.
  EXPECT_TRUE(fixture.storage.Has(PlaceOf(first)));
  EXPECT_TRUE(fixture.storage.Has(PlaceOf(second)));
  EXPECT_TRUE(bn::core::IsStoragePath(PlaceOf(first)));
}

TEST(BookShelf, ReportsANameTooLongForTheCard) {
  // The EPUB's path is one byte too long for storage.
  const std::string epub = std::string(244, 'n') + ".epub";
  ASSERT_EQ(7 + epub.size(), bn::core::Storage::kMaxPath + 1);
  Fixture fixture;
  fixture.storage.Put("/books/" + epub, bn::test::Epub(bn::test::BookOfChapters(2, 3)));
  fixture.Book("short.epub");
  fixture.List();
  ASSERT_EQ(fixture.names.size(), 2U);
  EXPECT_FALSE(fixture.shelf->BeginOpen(fixture.names[0]).empty());
  EXPECT_TRUE(fixture.shelf->NameTooLong());
  EXPECT_EQ(fixture.shelf->ToBeMade(), BookShelf::Remake::kNo);
  ASSERT_TRUE(fixture.Open(1));
  EXPECT_FALSE(fixture.shelf->NameTooLong());
}

TEST(BookShelf, ListsTheEpubsInNameOrderAndSkipsHiddenFilesOtherFilesAndFolders) {
  Fixture fixture;
  fixture.storage.Put("/books/b.epub", {1});
  fixture.storage.Put("/books/A.EPUB", {1});
  fixture.storage.Put("/books/c.Epub", {1});
  fixture.storage.Put("/books/._a.epub", {1});
  fixture.storage.Put("/books/.hidden.epub", {1});
  fixture.storage.Put("/books/a.bundle", {1});
  fixture.storage.Put("/books/notes.txt", {1});
  fixture.storage.Put("/books/epub", {1});
  ASSERT_EQ(fixture.storage.MakeDirectory("/books/folder.epub"), bn::core::StorageStatus::kOk);
  fixture.storage.Put("/books/folder.epub/d.epub", {1});

  ASSERT_EQ(fixture.List(), bn::core::StorageStatus::kOk);
  EXPECT_EQ(fixture.names, (std::vector<std::string>{"A.EPUB", "b.epub", "c.Epub"}));
  EXPECT_EQ(fixture.shelf->Books(), 3U);
  EXPECT_EQ(fixture.shelf->ListedFirst(), 0U);
  static_cast<void>(fixture.shelf->BeginOpen(fixture.names[2]));
  EXPECT_EQ(fixture.shelf->EpubPath(), "/books/c.Epub");
  EXPECT_EQ(fixture.shelf->BundlePath(), BundleOf("c.Epub"));
}

TEST(BookShelf, ListsTheSizeAndTheTimeOfEachBooksFile) {
  Fixture fixture;
  fixture.storage.Put("/books/b.epub", {1, 2, 3});
  fixture.storage.Put("/books/a.epub", {1});
  fixture.storage.Put("/books/c.epub", {1, 2});
  // The window starts at the second book, so the listing keeps books on both
  // sides of it.
  ASSERT_EQ(fixture.List({.from = BookShelf::Window::From::kName, .name = "b.epub", .before = 1, .after = 2}),
            bn::core::StorageStatus::kOk);
  ASSERT_EQ(fixture.names, (std::vector<std::string>{"a.epub", "b.epub", "c.epub"}));
  for (const ListedBook& book : fixture.shelf->Listed()) {
    const std::expected<bn::core::FileInfo, bn::core::StorageStatus> info = fixture.storage.Stat("/books/" + book.name);
    ASSERT_TRUE(info.has_value());
    EXPECT_NE(info->modified, 0U);
    EXPECT_EQ(book.epub, (bn::reader::EpubStamp{.bytes = info->size, .modified = info->modified})) << book.name;
  }
}

TEST(BookShelf, OrdersNamesWithoutRegardToCaseAndThoseThatDifferInNothingElseByTheirBytes) {
  Fixture fixture;
  // The last name begins with a capital E with an acute accent, which comes
  // after all ASCII letters.
  const std::vector<std::string> ordered = {"10.epub",    "_notes.epub",      "Apple 2.epub", "APPLE.epub",
                                            "Apple.epub", "apple.epub",       "Banana.epub",  "cherry.EPUB",
                                            "Zen.epub",   "\xC3\x89mile.epub"};
  for (const std::string& name : ordered) {
    fixture.storage.Put("/books/" + name, {1});
  }
  ASSERT_EQ(fixture.List(), bn::core::StorageStatus::kOk);
  EXPECT_EQ(fixture.names, ordered);
}

TEST(BookShelf, KeepsAWindowOfBooksWhoseNamesMixCapitalsAndSmallLetters) {
  // Short names of few letters, many of which differ only in case.
  // NOLINTNEXTLINE(bugprone-random-generator-seed): the same books every run, so that a failure can be found again.
  std::mt19937 random(20261223);
  static constexpr std::string_view kLetters = "aAbBzZ_2";
  const auto newName = [&random] {
    std::string name;
    const std::size_t length = 1 + Below(random, 4);
    while (name.size() < length) {
      name.push_back(kLetters[Below(random, kLetters.size())]);
    }
    return name + ".epub";
  };
  // Computes the same order in another way: first by the name in lower case,
  // and then by the name.
  const auto keyOf = [](std::string name) {
    std::string small = name;
    for (char& ch : small) {
      ch = ch >= 'A' && ch <= 'Z' ? static_cast<char>(ch + ('a' - 'A')) : ch;
    }
    return std::pair(small, std::move(name));
  };
  Fixture fixture;
  std::vector<std::pair<std::string, std::string>> sorted;
  while (sorted.size() < 300) {
    const std::string name = newName();
    if (!fixture.storage.Has("/books/" + name)) {
      fixture.storage.Put("/books/" + name, {1});
      sorted.push_back(keyOf(name));
    }
  }
  std::ranges::sort(sorted);
  using From = BookShelf::Window::From;
  for (int trial = 0; trial < 400; ++trial) {
    fixture.storage.listBackwards = trial % 2 == 1;
    // The name may or may not be a book's.
    const std::string name = newName();
    const bool past = Below(random, 2) == 1;
    ASSERT_EQ(fixture.List({.from = past ? From::kPastName : From::kName, .name = name, .before = 10, .after = 10}),
              bn::core::StorageStatus::kOk);

    const auto at =
        past ? std::ranges::upper_bound(sorted, keyOf(name)) : std::ranges::lower_bound(sorted, keyOf(name));
    const auto start = static_cast<std::size_t>(at - sorted.begin());
    const std::size_t first = start - std::min<std::size_t>(start, 10);
    std::vector<std::string> expected;
    for (std::size_t index = first; index < std::min(sorted.size(), start + 10); ++index) {
      expected.push_back(sorted[index].second);
    }
    EXPECT_EQ(fixture.names, expected) << "trial " << trial << " from " << name;
    EXPECT_EQ(fixture.shelf->ListedFirst(), first) << "trial " << trial << " from " << name;
  }
}

TEST(BookShelf, KeepsTheWindowOfBooksItIsAskedForWhateverOrderTheFolderListsThemIn) {
  // The card lists a thousand books in the order of their names, and in every
  // second trial in reverse.
  // NOLINTNEXTLINE(bugprone-random-generator-seed): the same books every run, so that a failure can be found again.
  std::mt19937 random(20261218);
  Fixture fixture;
  std::vector<std::string> sorted;
  while (sorted.size() < 1000) {
    const std::string name = std::to_string(Below(random, 1000000)) + ".epub";
    if (!fixture.storage.Has("/books/" + name)) {
      fixture.storage.Put("/books/" + name, {1});
      sorted.push_back(name);
    }
  }
  std::ranges::sort(sorted);
  // The position of a name in the sorted list, or the position where it would
  // be.
  const auto placeOf = [&sorted](std::string_view name) {
    return static_cast<std::size_t>(std::ranges::lower_bound(sorted, name) - sorted.begin());
  };
  using From = BookShelf::Window::From;
  for (int trial = 0; trial < 200; ++trial) {
    fixture.storage.listBackwards = trial % 2 == 1;
    BookShelf::Window window;
    window.from = static_cast<From>(Below(random, 4));
    // A book's name, or a name between two books.
    std::string name = sorted[Below(random, sorted.size())];
    if (Below(random, 2) == 0) {
      name.insert(name.size() - 5, "5");
    }
    window.name = name;
    window.before = Below(random, BookShelf::kMostListed + 10);
    window.after = Below(random, BookShelf::kMostListed + 10);
    ASSERT_EQ(fixture.List(window), bn::core::StorageStatus::kOk);

    // The number of books before the window's position.
    std::size_t start = 0;
    switch (window.from) {
      case From::kStart:
        start = 0;
        break;
      case From::kName:
        start = placeOf(name);
        break;
      case From::kPastName:
        start = placeOf(name) + (std::ranges::binary_search(sorted, name) ? 1 : 0);
        break;
      case From::kEnd:
        start = sorted.size();
        break;
    }
    const std::size_t before = std::min(window.before, BookShelf::kMostListed);
    const std::size_t after = std::min(window.after, BookShelf::kMostListed - before);
    const std::size_t first = start - std::min(start, before);
    const std::size_t end = std::min(sorted.size(), start + after);
    const std::vector<std::string> expected(sorted.begin() + static_cast<std::ptrdiff_t>(first),
                                            sorted.begin() + static_cast<std::ptrdiff_t>(end));
    EXPECT_EQ(fixture.names, expected) << "trial " << trial;
    EXPECT_EQ(fixture.shelf->ListedFirst(), first) << "trial " << trial;
    EXPECT_EQ(fixture.shelf->Books(), sorted.size());
    EXPECT_LE(fixture.names.size(), BookShelf::kMostListed);
  }
}

TEST(BookShelf, ListsTheOpenBookThenTheBooksReadLastThenTheOthersByName) {
  Fixture fixture;
  for (const char* name : {"c.epub", "a.epub", "d.epub", "b.epub", "e.epub", "f.epub"}) {
    fixture.storage.Put(std::string("/books/") + name, {1});
  }
  bn::reader::ReadingOrder order;
  order.Begin("d.epub");
  order.MakeRoom(4);
  order.Add("b.epub", 1, 3);
  order.Add("d.epub", 1, 4);
  order.Add("e.epub", 1, 8);
  order.Add("a.epub", 2, 9);  // The EPUB has another size, so this is another book.
  const std::vector<std::string> all = {"d.epub", "e.epub", "b.epub", "a.epub", "c.epub", "f.epub"};
  for (const bool backwards : {false, true}) {
    fixture.storage.listBackwards = backwards;
    ASSERT_EQ(fixture.List({.after = 6}, &order), bn::core::StorageStatus::kOk);
    EXPECT_EQ(fixture.names, all);
    const std::vector<ListedBook> books = fixture.shelf->Listed();
    EXPECT_EQ(books[0].read, bn::reader::ReadingOrder::kOpen);
    EXPECT_EQ(books[1].read, 8U);
    EXPECT_EQ(books[3].read, 0U);

    // List the books before and after each book.
    using From = BookShelf::Window::From;
    for (std::size_t at = 0; at < all.size(); ++at) {
      ASSERT_EQ(
          fixture.List({.from = From::kPastName, .name = books[at].name, .read = books[at].read, .after = 2}, &order),
          bn::core::StorageStatus::kOk);
      const auto from = all.begin() + static_cast<std::ptrdiff_t>(at) + 1;
      const auto end = all.begin() + static_cast<std::ptrdiff_t>(std::min(at + 3, all.size()));
      EXPECT_EQ(fixture.names, std::vector<std::string>(from, end)) << "after " << all[at];
      EXPECT_EQ(fixture.shelf->ListedFirst(), at + 1);
      EXPECT_EQ(fixture.shelf->FirstRead(), bn::reader::ReadingOrder::kOpen) << "outside the window";
      ASSERT_EQ(
          fixture.List({.from = From::kName, .name = books[at].name, .read = books[at].read, .before = 6}, &order),
          bn::core::StorageStatus::kOk);
      EXPECT_EQ(fixture.names, std::vector<std::string>(all.begin(), from - 1)) << "before " << all[at];
    }
  }
  // Without a ReadingOrder, only the names decide.
  ASSERT_EQ(fixture.List({.after = 2}), bn::core::StorageStatus::kOk);
  EXPECT_EQ(fixture.shelf->FirstRead(), 0U);
  EXPECT_EQ(fixture.names, (std::vector<std::string>{"a.epub", "b.epub"}));
}

TEST(BookShelf, ReportsThatABookWithNoBundleNeedsOneMade) {
  Fixture fixture;
  fixture.storage.Put("/books/d.Epub", {1});
  EXPECT_EQ(fixture.shelf->BeginOpen("d.Epub"), "not found");
  EXPECT_EQ(fixture.shelf->ToBeMade(), Remake::kNoBundle);
  EXPECT_EQ(fixture.shelf->EpubPath(), "/books/d.Epub");
  EXPECT_EQ(fixture.shelf->BundlePath(), BundleOf("d.Epub"));
  EXPECT_FALSE(fixture.shelf->Opened());
}

TEST(BookShelf, FindsABookByItsPathOnlyWhereTheCardHoldsItAtTheTopOfTheBooksFolder) {
  Fixture fixture;
  EXPECT_FALSE(fixture.shelf->FindBook("/books/a.epub"));

  fixture.storage.Put("/books/b.epub", {1});
  fixture.storage.Put("/books/a.epub", {1});
  fixture.storage.Put("/books/notes.txt", {1});
  fixture.storage.Put("/books/.hidden.epub", {1});
  ASSERT_EQ(fixture.storage.MakeDirectory("/books/folder.epub"), bn::core::StorageStatus::kOk);
  fixture.storage.Put("/books/folder.epub/d.epub", {1});

  EXPECT_EQ(fixture.shelf->FindBook("/books/a.epub"), "a.epub");
  EXPECT_EQ(fixture.shelf->FindBook("/books/b.epub"), "b.epub");
  EXPECT_FALSE(fixture.shelf->FindBook(""));
  EXPECT_FALSE(fixture.shelf->FindBook("/books/gone.epub"));
  EXPECT_FALSE(fixture.shelf->FindBook("/elsewhere/a.epub"));
  EXPECT_FALSE(fixture.shelf->FindBook("/books-a.epub"));
  EXPECT_FALSE(fixture.shelf->FindBook("/books/notes.txt"));
  EXPECT_FALSE(fixture.shelf->FindBook("/books/.hidden.epub"));
  EXPECT_FALSE(fixture.shelf->FindBook("/books/folder.epub"));
  EXPECT_FALSE(fixture.shelf->FindBook("/books/folder.epub/d.epub"));
}

TEST(BookShelf, FindsTheSavedPathOnceTheCardIsBack) {
  Fixture fixture;
  fixture.storage.Put("/books/a.epub", {1});
  fixture.storage.TakeOut();
  ASSERT_EQ(fixture.List(), bn::core::StorageStatus::kAbsent);
  EXPECT_FALSE(fixture.shelf->FindBook("/books/a.epub"));

  fixture.storage.PutBack();
  ASSERT_EQ(fixture.storage.Start(), bn::core::StorageStatus::kOk);
  EXPECT_EQ(fixture.shelf->FindBook("/books/a.epub"), "a.epub");
}

TEST(BookShelf, LimitsEachTurnEvenForSkippedEntriesAndYieldsAfterASlowRead) {
  Fixture fixture;
  for (int i = 0; i < 16; ++i) {
    fixture.storage.Put("/books/" + std::to_string(i) + ".txt", {1});
  }
  fixture.shelf->BeginList({.after = 1});
  const auto turn = [&fixture] {
    return fixture.shelf->ListTurn({fixture.clock, bn::reader::WorkPolicy::Foreground(fixture.clock.NowUs())});
  };
  // The 17th read fails, so the first turn must end before it.
  fixture.storage.failListingAfter = 16;
  ASSERT_FALSE(turn());
  EXPECT_EQ(fixture.storage.failListingAfter, 0);
  EXPECT_EQ(turn(), bn::core::StorageStatus::kFailed);
  EXPECT_EQ(fixture.storage.directoryCloses, 1);

  fixture.clock.step = 20'000;
  fixture.storage.failListingAfter = 2;
  fixture.shelf->BeginList({.after = 1});
  ASSERT_FALSE(turn());
  EXPECT_EQ(fixture.storage.failListingAfter, 1);
  fixture.storage.failListingAfter = -1;
  fixture.clock.step = 10;
  EXPECT_EQ(turn(), bn::core::StorageStatus::kOk);
  EXPECT_EQ(fixture.storage.directoryCloses, 2);
}

TEST(BookShelf, ReturnsToInputBetweenSkippedEntriesAndResumesTheSameListing) {
  Fixture fixture;
  fixture.storage.Put("/books/a.txt", {1});
  fixture.storage.Put("/books/b.epub", {1});
  fixture.shelf->BeginList({.after = 1});
  bn::test::FakeInput input;
  input.Press(bn::core::Button::kDown, 0);
  fixture.storage.failListingAfter = 2;
  ASSERT_FALSE(fixture.shelf->ListTurn({fixture.clock, UINT64_MAX, &input}));
  EXPECT_EQ(fixture.storage.failListingAfter, 1);
  EXPECT_EQ(fixture.storage.directoryCloses, 0);
  bn::core::InputEvent event{};
  ASSERT_TRUE(input.Next(event));
  fixture.storage.failListingAfter = -1;
  EXPECT_EQ(fixture.shelf->ListTurn({fixture.clock, UINT64_MAX, &input}), bn::core::StorageStatus::kOk);
  ASSERT_EQ(fixture.shelf->Listed().size(), 1U);
  EXPECT_EQ(fixture.shelf->Listed().front().name, "b.epub");
  EXPECT_EQ(fixture.storage.directoryCloses, 1);
}

TEST(BookShelf, KeepsNamesOnlyAfterTheLastEntryAndClosesAnInterruptedListing) {
  Fixture fixture;
  fixture.storage.Put("/books/a.epub", {1});
  fixture.storage.Put("/books/b.epub", {1});
  fixture.shelf->BeginList({.after = 2});
  ASSERT_FALSE(fixture.shelf->ListStep());
  EXPECT_TRUE(fixture.shelf->Listed().empty());
  EXPECT_EQ(fixture.storage.directoryCloses, 0);
  ASSERT_FALSE(fixture.shelf->ListStep());
  EXPECT_TRUE(fixture.shelf->Listed().empty());
  ASSERT_EQ(fixture.shelf->ListStep(), bn::core::StorageStatus::kOk);
  EXPECT_EQ(fixture.shelf->Listed().size(), 2U);
  EXPECT_EQ(fixture.storage.directoryCloses, 1);

  // Another listing discards the names of the last one.
  fixture.shelf->BeginList({.after = 2});
  EXPECT_TRUE(fixture.shelf->Listed().empty());
  ASSERT_FALSE(fixture.shelf->ListStep());
  fixture.NewShelf();
  EXPECT_EQ(fixture.storage.directoryCloses, 2);
  ASSERT_EQ(fixture.List(), bn::core::StorageStatus::kOk);
  EXPECT_EQ(fixture.names.size(), 2U);
}

TEST(BookShelf, DiscardsAnIncompleteListingAndCanListTheFolderAgain) {
  for (const int entries : {0, 1}) {
    Fixture fixture;
    fixture.storage.Put("/books/a.epub", {1});
    fixture.storage.Put("/books/b.epub", {1});
    fixture.storage.failListingAfter = entries;
    EXPECT_EQ(fixture.List(), bn::core::StorageStatus::kFailed);
    EXPECT_TRUE(fixture.names.empty());
    EXPECT_EQ(fixture.shelf->Books(), 0U);
    EXPECT_EQ(fixture.storage.directoryCloses, 1);

    fixture.storage.failListingAfter = -1;
    ASSERT_EQ(fixture.List(), bn::core::StorageStatus::kOk);
    EXPECT_EQ(fixture.names, (std::vector<std::string>{"a.epub", "b.epub"}));
    EXPECT_EQ(fixture.storage.directoryCloses, 2);
  }
}

TEST(BookShelf, ListsNoBookFromACardWithNoBooksFolder) {
  bn::test::FakeStorage storage;
  ASSERT_EQ(storage.Start(), bn::core::StorageStatus::kOk);
  SteppingClock clock;
  bn::test::TraceFixture<64> trace;
  bn::test::FakeSink sink;
  bn::core::TraceStream stream{trace.tracer, sink};
  BookShelf shelf(storage, clock, stream);
  shelf.BeginList({.after = 1});
  EXPECT_EQ(shelf.ListStep(), bn::core::StorageStatus::kNotFound);
  EXPECT_TRUE(shelf.Listed().empty());
  EXPECT_EQ(shelf.Books(), 0U);
}

TEST(BookShelf, OpensABookAndReadsItsChapterCountAndLanguage) {
  Fixture fixture;
  fixture.Book("a.epub", "fr");
  fixture.Book("b.epub");
  fixture.List();

  ASSERT_TRUE(fixture.Open(0));
  const std::size_t first = fixture.shelf->Book();
  EXPECT_EQ(fixture.shelf->Name(), "a.epub");
  EXPECT_EQ(fixture.shelf->BundlePath(), BundleOf("a.epub"));
  EXPECT_EQ(fixture.shelf->Chapters(), 2U);
  EXPECT_EQ(fixture.shelf->Language(), "fr");
  // Opening another book closes the first.
  ASSERT_TRUE(fixture.Open(1));
  EXPECT_EQ(fixture.shelf->Name(), "b.epub");
  EXPECT_EQ(fixture.shelf->Language(), "");
  // Book() changes only when another book is chosen.
  EXPECT_NE(fixture.shelf->Book(), first);
  const std::size_t second = fixture.shelf->Book();
  ASSERT_TRUE(fixture.Open(1));
  EXPECT_EQ(fixture.shelf->Book(), second);
}

TEST(BookShelf, KeepsTheChapterCountWhereItCannotOpenTheSameBookAgain) {
  Fixture fixture;
  fixture.Book("a.epub");
  fixture.Book("b.epub");
  fixture.List();
  ASSERT_TRUE(fixture.Open(0));
  ASSERT_EQ(fixture.shelf->Chapters(), 2U);
  fixture.storage.failReads = true;
  static_cast<void>(fixture.shelf->BeginReopen());
  while (fixture.shelf->OpenStep()) {
  }
  EXPECT_FALSE(fixture.shelf->Opened());
  EXPECT_EQ(fixture.shelf->Chapters(), 2U);
  // The number of chapters of another book is unknown until it is open.
  EXPECT_FALSE(fixture.Open(1));
  EXPECT_EQ(fixture.shelf->Chapters(), 0U);
}

TEST(BookShelf, OpensNoBookFromAFileThatIsNotABundleAndReportsItMustBeRebuilt) {
  Fixture fixture;
  fixture.Book("a.epub");
  fixture.storage.Put(BundleOf("a.epub"), std::vector<std::uint8_t>(8192, 0x5A));
  fixture.Book("b.epub");
  // A bundle of another version of the format.
  std::vector<std::uint8_t> bytes = fixture.storage.Contents(BundleOf("b.epub"));
  bytes[4] = static_cast<std::uint8_t>(bytes[4] + 1);
  fixture.storage.Put(BundleOf("b.epub"), bytes);
  fixture.List();

  EXPECT_FALSE(fixture.Open(0));
  EXPECT_EQ(fixture.shelf->Chapters(), 0U);
  EXPECT_EQ(fixture.shelf->ToBeMade(), Remake::kUnusable);
  EXPECT_EQ(fixture.shelf->Unusable(), bn::epub::BundleStatus::kNotBundle);
  EXPECT_FALSE(fixture.Open(1));
  EXPECT_EQ(fixture.shelf->ToBeMade(), Remake::kUnusable);
  EXPECT_EQ(fixture.shelf->Unusable(), bn::epub::BundleStatus::kOtherVersion);
  // The shelf has closed the file, so that the importer can make the bundle
  // again.
  EXPECT_EQ(fixture.storage.OpenCount(), 0);
}

TEST(BookShelf, OpensABundleBuiltFromItsEpubAndReportsThatAChangedEpubNeedsItRebuilt) {
  Fixture fixture;
  fixture.EpubBook("a.epub");
  fixture.List();
  ASSERT_TRUE(fixture.Open(0));
  EXPECT_EQ(fixture.shelf->ToBeMade(), Remake::kNo);
  EXPECT_EQ(fixture.storage.OpenCount(), 1);  // The bundle is open, and the shelf has closed the EPUB.

  // The same files in another order: the length is the same, but the directory
  // differs.
  const std::vector<std::uint8_t> same = fixture.storage.Contents("/books/a.epub");
  const std::vector<std::uint8_t> reordered = bn::test::Epub(bn::test::BookOfChapters(2, 3, "xx", true));
  ASSERT_EQ(reordered.size(), same.size());
  ASSERT_NE(reordered, same);
  // A file of the same length that is not a ZIP file, and an EPUB of another
  // length.
  const std::vector<std::vector<std::uint8_t>> others = {reordered, std::vector<std::uint8_t>(same.size(), 0x41),
                                                         bn::test::Epub(bn::test::BookOfChapters(3, 3))};
  for (std::size_t i = 0; i < others.size(); ++i) {
    fixture.storage.Put("/books/a.epub", others[i]);
    EXPECT_FALSE(fixture.Open(0)) << i;
    EXPECT_EQ(fixture.shelf->ToBeMade(), Remake::kOtherEpub) << i;
    EXPECT_EQ(fixture.storage.OpenCount(), 0) << i;
  }

  // Without the EPUB, the shelf accepts the bundle.
  ASSERT_EQ(fixture.storage.Remove("/books/a.epub"), bn::core::StorageStatus::kOk);
  EXPECT_TRUE(fixture.Open(0));
  EXPECT_EQ(fixture.shelf->ToBeMade(), Remake::kNo);
}

TEST(BookShelf, ReportsABundleBuiltUnderOtherImportRulesAsNeedingToBeRebuilt) {
  constexpr std::uint16_t kText = bn::epub::kImportTextRules;
  constexpr std::uint16_t kVersion = bn::epub::kImportVersion;
  // Each of the two versions, lower and higher than the importer's.
  struct Rules {
    std::uint16_t textRules = 0;
    std::uint16_t importer = 0;
  };
  const std::vector<Rules> others = {{static_cast<std::uint16_t>(kText - 1), kVersion},
                                     {static_cast<std::uint16_t>(kText + 1), kVersion},
                                     {kText, static_cast<std::uint16_t>(kVersion - 1)},
                                     {kText, static_cast<std::uint16_t>(kVersion + 1)}};
  for (const Rules& rules : others) {
    const std::string made = std::to_string(rules.textRules) + " and import version " + std::to_string(rules.importer);
    Fixture fixture;
    fixture.Book("a.epub", {}, 2, rules.textRules, rules.importer);
    fixture.List();
    fixture.storage.reads.clear();
    EXPECT_FALSE(fixture.Open(0)) << made;
    EXPECT_EQ(fixture.shelf->ToBeMade(), Remake::kOtherRules) << made;
    // The shelf has closed the bundle, and has not read the EPUB.
    EXPECT_EQ(fixture.storage.OpenCount(), 0) << made;
    for (const bn::test::FakeStorage::ReadCall& read : fixture.storage.reads) {
      EXPECT_NE(read.path, "/books/a.epub") << made;
    }
    EXPECT_NE(fixture.Log().find("book: its bundle was made under text rules " + made + ", and the importer's are " +
                                 std::to_string(kText) + " and " + std::to_string(kVersion) +
                                 "; the bundle must be made again\n"),
              std::string::npos)
        << fixture.Log();

    // Without the EPUB, the importer cannot make the bundle again, so the shelf
    // accepts it.
    ASSERT_EQ(fixture.storage.Remove("/books/a.epub"), bn::core::StorageStatus::kOk);
    EXPECT_TRUE(fixture.Open(0)) << made;
    EXPECT_EQ(fixture.shelf->ToBeMade(), Remake::kNo) << made;
  }

  // A bundle made under the importer's own rules opens.
  Fixture fixture;
  fixture.Book("a.epub");
  fixture.List();
  EXPECT_TRUE(fixture.Open(0));
  EXPECT_EQ(fixture.shelf->ToBeMade(), Remake::kNo);
  EXPECT_EQ(fixture.Log().find("must be made again"), std::string::npos) << fixture.Log();
}

TEST(BookShelf, KeepsTheBundleWhenTheCardFailsToReadItsTablesOrItsEpub) {
  // Fail each read that opening the book makes, one in each run. The bundle and
  // the EPUB are correct, so the shelf must never request another bundle. The
  // EPUB's ZIP directory is longer than the shelf's buffer, so some reads fail
  // while the shelf opens the EPUB, and others while it computes the checksum.
  bool tableFailed = false;
  bool checkFailed = false;
  for (int after = 0; after < 200; ++after) {
    Fixture fixture;
    fixture.Book("a.epub", {}, 80);
    ASSERT_GT(DirectoryBytes(fixture.storage.Contents("/books/a.epub")), 4096U);
    fixture.List();
    fixture.storage.failReadAfter = after;
    fixture.storage.failReadCount = 1;
    const bool opened = fixture.Open(0);
    EXPECT_EQ(fixture.shelf->ToBeMade(), Remake::kNo) << "after " << after << " reads";
    if (fixture.Log().find("the card failed to read the strings table of its bundle (store failed); the shelf uses "
                           "the bundle as it is") != std::string::npos) {
      tableFailed = true;
      EXPECT_TRUE(opened) << "after " << after << " reads";
    }
    if (fixture.Log().find("the card failed to read the EPUB") != std::string::npos) {
      // The shelf has not checked the EPUB, so the importer must check it.
      checkFailed = true;
      EXPECT_FALSE(fixture.shelf->EpubChecked()) << "after " << after << " reads";
    }
    if (fixture.storage.readsFailed == 0) {
      break;  // Opening the book makes only `after` reads.
    }
  }
  EXPECT_TRUE(tableFailed);
  EXPECT_TRUE(checkFailed);
}

TEST(BookShelf, ChecksTheEpubAfterTheCardFailsToReadTheBundlesTables) {
  // Fail each read that opening the book makes, one in each run, until the
  // failed read is of a table.
  bool tableFailed = false;
  for (int after = 0; after < 20 && !tableFailed; ++after) {
    Fixture fixture;
    fixture.Book("a.epub");
    // An EPUB of another length replaces the bundle's own.
    fixture.storage.Put("/books/a.epub", bn::test::Epub(bn::test::BookOfChapters(3, 3)));
    fixture.List();
    fixture.storage.failReadAfter = after;
    fixture.storage.failReadCount = 1;
    static_cast<void>(fixture.Open(0));
    if (fixture.Log().find("the card failed to read the strings table of its bundle") != std::string::npos) {
      tableFailed = true;
      EXPECT_EQ(fixture.shelf->ToBeMade(), Remake::kOtherEpub) << "after " << after << " reads";
    }
  }
  EXPECT_TRUE(tableFailed);
}

TEST(BookShelf, ChecksTheEpubOnceEachTimeTheBookIsChosen) {
  Fixture fixture;
  fixture.EpubBook("a.epub");
  fixture.List();
  EXPECT_FALSE(fixture.shelf->EpubChecked());
  ASSERT_TRUE(fixture.Open(0));
  EXPECT_TRUE(fixture.shelf->EpubChecked());
  // The shelf does not check the EPUB again when it only opens the bundle
  // again.
  fixture.storage.Put("/books/a.epub", bn::test::Epub(bn::test::BookOfChapters(3, 3)));
  fixture.shelf->CloseBundle();
  ASSERT_TRUE(fixture.shelf->BeginReopen().empty());
  while (fixture.shelf->OpenStep()) {
  }
  EXPECT_TRUE(fixture.shelf->Opened());
  EXPECT_TRUE(fixture.shelf->EpubChecked());
  // The shelf checks the EPUB again when the reader chooses the book again.
  EXPECT_FALSE(fixture.Open(0));
  EXPECT_EQ(fixture.shelf->ToBeMade(), Remake::kOtherEpub);
  EXPECT_FALSE(fixture.shelf->EpubChecked());
}

TEST(BookShelf, OpensTheBundlesFileAgainForUpdateAndForReadingAndKeepsTheBundleOpen) {
  Fixture fixture;
  fixture.EpubBook("a.epub");
  fixture.List();
  ASSERT_TRUE(fixture.Open(0));
  const std::string bundle = BundleOf("a.epub");
  bn::core::FileHandle other = bn::core::kNoFile;

  // For update: the shelf does not read the bundle again, and no other code can
  // open the file.
  const std::size_t reads = fixture.storage.reads.size();
  EXPECT_EQ(fixture.shelf->OpenFileAgain(bn::core::OpenMode::kUpdate), bn::core::StorageStatus::kOk);
  EXPECT_EQ(fixture.storage.reads.size(), reads);
  EXPECT_TRUE(fixture.shelf->Bundle().IsOpen());
  EXPECT_EQ(fixture.storage.Open(bundle, bn::core::OpenMode::kRead), std::unexpected(bn::core::StorageStatus::kFailed));
  const std::expected<bn::epub::BundleChapter, bn::epub::BundleStatus> record = fixture.shelf->Bundle().ReadChapter(0);
  ASSERT_TRUE(record.has_value());

  // For reading: other code can open the file again.
  EXPECT_EQ(fixture.shelf->OpenFileAgain(bn::core::OpenMode::kRead), bn::core::StorageStatus::kOk);
  EXPECT_TRUE(fixture.shelf->Bundle().IsOpen());
  EXPECT_EQ(fixture.storage.OpenCount(), 1);
  other = fixture.storage.Open(bundle, bn::core::OpenMode::kRead).value_or(bn::core::kNoFile);
  ASSERT_NE(other, bn::core::kNoFile);

  // While other code has the file open, the shelf cannot open it for update,
  // and closes the bundle.
  EXPECT_EQ(fixture.shelf->OpenFileAgain(bn::core::OpenMode::kUpdate), bn::core::StorageStatus::kFailed);
  EXPECT_FALSE(fixture.shelf->Bundle().IsOpen());
  EXPECT_FALSE(fixture.shelf->File().IsOpen());
  fixture.storage.Close(other);
  EXPECT_EQ(fixture.storage.OpenCount(), 0);
}

TEST(BookShelf, ReportsABundleWithATableThatDoesNotMatchItsChecksumAsNeedingToBeRebuilt) {
  // Every table of this book's bundle has content. Change the last byte of one
  // table in each run.
  for (const bn::epub::BundleTable table :
       {bn::epub::BundleTable::kStrings, bn::epub::BundleTable::kSpine, bn::epub::BundleTable::kPictures,
        bn::epub::BundleTable::kContents, bn::epub::BundleTable::kPaths}) {
    const std::string name = bn::epub::BundleTableName(table);
    Fixture fixture;
    fixture.EpubBook("a.epub", bn::test::BookOfEveryKind());
    fixture.List();
    ASSERT_TRUE(fixture.Open(0)) << name;
    const std::uint32_t bytes = fixture.shelf->Bundle().Table(table).bytes;
    ASSERT_GT(bytes, 0U) << name;
    fixture.shelf->CloseBundle();
    ASSERT_TRUE(bn::test::FlipTableBit(fixture.storage, BundleOf("a.epub"), table, bytes - 1)) << name;

    EXPECT_FALSE(fixture.Open(0)) << name;
    EXPECT_EQ(fixture.shelf->ToBeMade(), Remake::kUnusable) << name;
    EXPECT_EQ(fixture.shelf->Unusable(), bn::epub::BundleStatus::kDamaged) << name;
    EXPECT_NE(fixture.Log().find("book: the " + name +
                                 " table of its bundle does not match its checksum; the bundle must be made again"),
              std::string::npos)
        << fixture.Log();
    // The shelf has closed the file, so that the importer can make the bundle
    // again.
    EXPECT_EQ(fixture.storage.OpenCount(), 0) << name;
  }
}

TEST(BookShelf, ChecksTheBundlesTablesOnceEachTimeTheBookIsChosen) {
  Fixture fixture;
  fixture.EpubBook("a.epub");
  fixture.List();
  ASSERT_TRUE(fixture.Open(0));
  // The shelf does not check the tables again when it only opens the bundle
  // again.
  fixture.shelf->CloseBundle();
  ASSERT_TRUE(bn::test::FlipTableBit(fixture.storage, BundleOf("a.epub"), bn::epub::BundleTable::kSpine, 0));
  ASSERT_TRUE(fixture.shelf->BeginReopen().empty());
  while (fixture.shelf->OpenStep()) {
  }
  EXPECT_TRUE(fixture.shelf->Opened());
  // The shelf checks them again when the reader chooses the book again.
  EXPECT_FALSE(fixture.Open(0));
  EXPECT_EQ(fixture.shelf->ToBeMade(), Remake::kUnusable);
  EXPECT_EQ(fixture.shelf->Unusable(), bn::epub::BundleStatus::kDamaged);
}

TEST(BookShelf, ChecksEveryTableOfABookChosenWhileItChecksTheTablesOfAnother) {
  Fixture fixture;
  fixture.EpubBook("a.epub");
  fixture.EpubBook("b.epub");
  // Change the first byte of the second book's strings table.
  ASSERT_TRUE(bn::test::FlipTableBit(fixture.storage, BundleOf("b.epub"), bn::epub::BundleTable::kStrings, 0));
  fixture.List();

  // Open the first book until the shelf reads its strings table, which begins
  // after the header page.
  const std::string first = BundleOf("a.epub");
  const auto tablesRead = [&] {
    return std::ranges::any_of(fixture.storage.reads, [&](const bn::test::FakeStorage::ReadCall& call) {
      return call.path == first && call.offset == bn::epub::kBundlePageBytes;
    });
  };
  ASSERT_TRUE(fixture.shelf->BeginOpen(fixture.names[0]).empty());
  while (!tablesRead() && fixture.shelf->OpenStep()) {
  }
  ASSERT_TRUE(tablesRead());

  // Choose the second book. The shelf must check all of its tables.
  EXPECT_FALSE(fixture.Open(1));
  EXPECT_EQ(fixture.shelf->BundlePath(), BundleOf("b.epub"));
  EXPECT_EQ(fixture.shelf->ToBeMade(), Remake::kUnusable);
  EXPECT_EQ(fixture.shelf->Unusable(), bn::epub::BundleStatus::kDamaged);
  EXPECT_NE(fixture.Log().find("book: the strings table of its bundle does not match its checksum"), std::string::npos)
      << fixture.Log();
}

TEST(BookShelf, SavesAKeptPlaceOnceAndReadsItBackAtTheNextStart) {
  Fixture fixture;
  fixture.Book("a.epub");
  fixture.List();
  ASSERT_TRUE(fixture.Open(0));
  EXPECT_FALSE(fixture.shelf->ReadPlace());

  fixture.shelf->KeepPlace(1, ChapterPlace{.block = 3, .into = 5}, 300);
  EXPECT_TRUE(fixture.shelf->PlaceKept());
  fixture.shelf->SavePlace();
  EXPECT_FALSE(fixture.shelf->PlaceKept());
  EXPECT_EQ(fixture.shelf->PlacesSaved(), 1U);
  // The shelf has created the folder of places.
  EXPECT_TRUE(fixture.storage.Has(PlaceOf("a.epub")));
  // The shelf does not write the same place again.
  fixture.shelf->KeepPlace(1, ChapterPlace{.block = 3, .into = 5}, 300);
  fixture.shelf->SavePlace();
  EXPECT_EQ(fixture.shelf->PlacesSaved(), 1U);

  fixture.NewShelf();
  fixture.List();
  ASSERT_TRUE(fixture.Open(0));
  ASSERT_TRUE(fixture.shelf->ReadPlace());
  EXPECT_EQ(fixture.shelf->Left().chapter, 1U);
  EXPECT_EQ(fixture.shelf->Left().block, 3U);
  EXPECT_EQ(fixture.shelf->Left().into, 5U);
  EXPECT_EQ(fixture.shelf->Left().source, 300U);
  // The shelf does not write a place that it read and that has not changed.
  fixture.shelf->KeepPlace(1, ChapterPlace{.block = 3, .into = 5}, 300);
  fixture.shelf->SavePlace();
  EXPECT_EQ(fixture.shelf->PlacesSaved(), 0U);
}

TEST(BookShelf, MakesTheReadersFolderToSaveAPlaceOnACardWithoutIt) {
  Fixture fixture;
  fixture.Book("a.epub");
  fixture.List();
  ASSERT_TRUE(fixture.Open(0));
  ASSERT_FALSE(fixture.storage.Has(std::string(bn::reader::kPlaceFolder)));
  fixture.shelf->KeepPlace(1, ChapterPlace{.block = 3, .into = 5}, 300);
  fixture.shelf->SavePlace();
  EXPECT_EQ(fixture.shelf->PlacesSaved(), 1U);
  EXPECT_TRUE(fixture.storage.Has(PlaceOf("a.epub")));
}

TEST(BookShelf, DoesNotOpenABookAtAPlaceThatTheBookDoesNotHave) {
  Fixture fixture;
  fixture.Book("a.epub");
  fixture.List();
  ASSERT_TRUE(fixture.Open(0));
  // The bundle has no such chapter.
  bn::epub::SavedPlace place;
  bn::epub::PlaceTheBook(fixture.shelf->Bundle().Book(), place);
  place.chapter = 5;
  bn::epub::PlaceFile file(fixture.storage);
  ASSERT_EQ(bn::core::MakeDirectories(fixture.storage, BookShelf::kPlaces), bn::core::StorageStatus::kOk);
  ASSERT_EQ(file.Write(PlaceOf("a.epub"), place), bn::epub::PlaceStatus::kOk);

  EXPECT_FALSE(fixture.shelf->ReadPlace());
}

TEST(BookShelf, ReadsAPlaceAgainWhenTheCardFailsToReadItOnce) {
  Fixture fixture;
  fixture.Book("a.epub");
  fixture.List();
  ASSERT_TRUE(fixture.Open(0));
  fixture.shelf->KeepPlace(1, ChapterPlace{.block = 3, .into = 5}, 300);
  fixture.shelf->SavePlace();
  ASSERT_EQ(fixture.shelf->PlacesSaved(), 1U);

  fixture.NewShelf();
  fixture.List();
  ASSERT_TRUE(fixture.Open(0));
  fixture.storage.failReadAfter = 0;
  ASSERT_TRUE(fixture.shelf->ReadPlace());
  EXPECT_EQ(fixture.storage.readsFailed, 1);
  EXPECT_EQ(fixture.shelf->Left().chapter, 1U);
  EXPECT_EQ(fixture.shelf->Left().block, 3U);
}

TEST(BookShelf, SavesNoPlaceForTheFirstPageKeptAfterTheCardFailsToReadTheSavedPlace) {
  Fixture fixture;
  fixture.Book("a.epub");
  fixture.List();
  ASSERT_TRUE(fixture.Open(0));
  fixture.shelf->KeepPlace(1, ChapterPlace{.block = 3, .into = 5}, 300);
  fixture.shelf->SavePlace();
  ASSERT_EQ(fixture.shelf->PlacesSaved(), 1U);

  fixture.NewShelf();
  fixture.List();
  ASSERT_TRUE(fixture.Open(0));
  fixture.storage.failReads = true;
  EXPECT_FALSE(fixture.shelf->ReadPlace());
  fixture.storage.failReads = false;
  // This is the page at which the book opens, so the file keeps the place that
  // it has.
  fixture.shelf->KeepPlace(0, ChapterPlace{}, 100);
  fixture.shelf->SavePlace();
  EXPECT_EQ(fixture.shelf->PlacesSaved(), 0U);
  bn::epub::PlaceFile file(fixture.storage);
  const std::expected<bn::epub::SavedPlace, bn::epub::PlaceStatus> held = file.Read(PlaceOf("a.epub"));
  ASSERT_TRUE(held.has_value());
  EXPECT_EQ(held->chapter, 1U);
  // The shelf saves the place of another page, and then that of the first page
  // when the reader returns to it.
  fixture.shelf->KeepPlace(0, ChapterPlace{.block = 4, .into = 0}, 500);
  fixture.shelf->SavePlace();
  EXPECT_EQ(fixture.shelf->PlacesSaved(), 1U);
  fixture.shelf->KeepPlace(0, ChapterPlace{}, 100);
  fixture.shelf->SavePlace();
  EXPECT_EQ(fixture.shelf->PlacesSaved(), 2U);
}

TEST(BookShelf, SavesAPlaceThatTheCardFailedToStoreAtTheNextRequest) {
  Fixture fixture;
  fixture.Book("a.epub");
  fixture.List();
  ASSERT_TRUE(fixture.Open(0));
  fixture.shelf->KeepPlace(1, ChapterPlace{.block = 3, .into = 5}, 300);
  fixture.storage.failWriteAfter = 0;
  fixture.shelf->SavePlace();
  ASSERT_EQ(fixture.storage.writesFailed, 1);
  EXPECT_EQ(fixture.shelf->PlacesSaved(), 0U);
  EXPECT_TRUE(fixture.shelf->PlaceKept());
  fixture.shelf->SavePlace();
  EXPECT_EQ(fixture.shelf->PlacesSaved(), 1U);
  EXPECT_FALSE(fixture.shelf->PlaceKept());
  bn::epub::PlaceFile file(fixture.storage);
  const std::expected<bn::epub::SavedPlace, bn::epub::PlaceStatus> held = file.Read(PlaceOf("a.epub"));
  ASSERT_TRUE(held.has_value());
  EXPECT_EQ(held->chapter, 1U);
  EXPECT_EQ(held->block, 3U);
}

TEST(BookShelf, GivesAPlaceUpOnceTheCardHasFailedToStoreItAsOftenAsTheShelfTries) {
  Fixture fixture;
  fixture.Book("a.epub");
  fixture.List();
  ASSERT_TRUE(fixture.Open(0));
  fixture.shelf->KeepPlace(1, ChapterPlace{.block = 3, .into = 5}, 300);
  fixture.storage.failWrites = bn::core::StorageStatus::kNoSpace;
  const int before = fixture.storage.writes;
  for (int tries = 1; tries < BookShelf::kMostPlaceTries; ++tries) {
    fixture.shelf->SavePlace();
    EXPECT_TRUE(fixture.shelf->PlaceKept()) << tries;
  }
  fixture.shelf->SavePlace();
  EXPECT_FALSE(fixture.shelf->PlaceKept());
  EXPECT_EQ(fixture.storage.writes - before, BookShelf::kMostPlaceTries);
  fixture.shelf->SavePlace();
  EXPECT_EQ(fixture.storage.writes - before, BookShelf::kMostPlaceTries);
  // The next place has its own number of tries.
  fixture.shelf->KeepPlace(1, ChapterPlace{.block = 4, .into = 0}, 400);
  fixture.shelf->SavePlace();
  EXPECT_TRUE(fixture.shelf->PlaceKept());
  fixture.storage.failWrites = bn::core::StorageStatus::kOk;
  fixture.shelf->SavePlace();
  EXPECT_EQ(fixture.shelf->PlacesSaved(), 1U);
}

TEST(BookShelf, ReadsTheBundleOfABookThatItOpenedWhicheverReadTheCardFailed) {
  int unchecked = 0;
  for (int after = 0; after < 100; ++after) {
    Fixture fixture;
    fixture.Book("a.epub", "fr");
    fixture.List();
    fixture.storage.failReadAfter = after;
    const bool opened = fixture.Open(0);
    fixture.storage.failReadAfter = -1;
    if (fixture.storage.readsFailed == 0) {
      break;  // Opening the book makes only `after` reads.
    }
    if (!opened) {
      continue;
    }
    // The card failed a read of a table or of the EPUB, and the shelf accepted
    // the bundle.
    if (fixture.Log().find("the shelf uses the bundle as it is") != std::string::npos) {
      ++unchecked;
      EXPECT_EQ(fixture.shelf->Language(), "fr") << "read " << after;
    }
    const std::expected<bn::epub::BundleChapter, bn::epub::BundleStatus> record =
        fixture.shelf->Bundle().ReadChapter(1);
    ASSERT_TRUE(record.has_value()) << "read " << after;
  }
  EXPECT_GE(unchecked, 1);
}

TEST(BookShelf, HasABookWhoseTitleCanBeReadAfterTheCardFailedToReadItsLanguage) {
  // The tables are longer than the file's buffer, so the shelf reads the
  // language from the card again after it has checked them.
  bn::test::BookTables tables;
  tables.title = "A title";
  for (int i = 0; i < 1000; ++i) {
    tables.contents.push_back({.depth = 0, .document = 1, .id = "", .label = "entry"});
  }
  int unnamed = 0;
  for (int after = 0; after < 100; ++after) {
    Fixture fixture;
    fixture.Book("a.epub", "fr", 2, bn::epub::kImportTextRules, bn::epub::kImportVersion, tables);
    fixture.List();
    fixture.storage.failReadAfter = after;
    const bool opened = fixture.Open(0);
    fixture.storage.failReadAfter = -1;
    if (fixture.storage.readsFailed == 0) {
      break;  // Opening the book makes only `after` reads.
    }
    if (!opened || !fixture.shelf->Language().empty()) {
      continue;
    }
    ++unnamed;
    std::array<std::uint8_t, 64> room{};
    const std::expected<std::string_view, bn::epub::BundleStatus> title =
        fixture.shelf->Bundle().ReadString(bn::epub::BundleString::kTitle, room);
    ASSERT_TRUE(title.has_value());
    EXPECT_EQ(*title, "A title");
  }
  EXPECT_EQ(unnamed, 1);
}

TEST(BookShelf, ReadsItsBundleAgainOnceItHasMendedTheFileThatTheCardFailed) {
  Fixture fixture;
  fixture.Book("a.epub");
  fixture.List();
  ASSERT_TRUE(fixture.Open(0));
  std::array<std::uint8_t, 4> few{};
  // The file's buffer now holds the first page.
  ASSERT_TRUE(fixture.shelf->File().ReadAt(0, few));
  fixture.storage.failReadAfter = 0;
  EXPECT_FALSE(fixture.shelf->File().ReadAt(bn::epub::kBundlePageBytes, few));
  ASSERT_EQ(fixture.storage.readsFailed, 1);
  // The card cannot open the file. The bundle stays open, so the shelf can try
  // again.
  fixture.storage.failSize = true;
  fixture.shelf->MendFile();
  EXPECT_TRUE(fixture.shelf->Bundle().IsOpen());
  EXPECT_FALSE(fixture.shelf->File().ReadAt(bn::epub::kBundlePageBytes, few));
  fixture.storage.failSize = false;
  fixture.shelf->MendFile();
  EXPECT_TRUE(fixture.shelf->File().ReadAt(bn::epub::kBundlePageBytes, few));
  const std::expected<bn::epub::BundleChapter, bn::epub::BundleStatus> record = fixture.shelf->Bundle().ReadChapter(1);
  ASSERT_TRUE(record.has_value());
  // MendFile() opens a file again only after a failure.
  const int opens = fixture.storage.opens;
  fixture.shelf->MendFile();
  EXPECT_EQ(fixture.storage.opens, opens);
}

TEST(BookShelf, ForgetsThePlaceKeptWhenAnotherBookIsOpened) {
  Fixture fixture;
  fixture.Book("a.epub");
  fixture.Book("b.epub");
  fixture.List();
  ASSERT_TRUE(fixture.Open(0));
  fixture.shelf->KeepPlace(0, ChapterPlace{}, 100);

  ASSERT_TRUE(fixture.Open(1));
  EXPECT_FALSE(fixture.shelf->PlaceKept());
  fixture.shelf->SavePlace();
  EXPECT_EQ(fixture.shelf->PlacesSaved(), 0U);
}

}  // namespace
