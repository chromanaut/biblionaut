#include "reader/library_screen.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <random>
#include <string>
#include <vector>

#include "core/byte_map.h"
#include "core/input.h"
#include "core/slot_file.h"
#include "core/storage.h"
#include "reader/book_menu.h"
#include "reader/book_progress.h"
#include "reader/book_shelf.h"
#include "reader/desk.h"
#include "reader/glyph_panel.h"
#include "reader/library_index.h"
#include "reader/listed_book.h"
#include "reader/menu.h"
#include "reader/part_spots.h"
#include "test_books.h"
#include "viewer_fixture.h"

namespace {

using bn::core::Button;
using bn::core::InputEventKind;
using bn::reader::BookProgress;
using bn::reader::BookShelf;
using bn::reader::LibraryScreen;
using bn::reader::ListedBook;

struct Library {
  Library() {
    for (const std::string& book : books) {
      Put(book);
    }
  }

  void Put(const std::string& book) { device.storage.Put("/books/" + book, {1}); }

  // Books on the card, whose names come in no order, up to `count` with the
  // two that the card has already; returns the names of all, in order.
  std::vector<std::string> PutMany(std::size_t count) {
    // NOLINTNEXTLINE(bugprone-random-generator-seed): the same books every run, so that a failure can be found again.
    std::mt19937 random(20261218);
    std::vector<std::string> names = books;
    while (names.size() < count) {
      const auto number = static_cast<std::size_t>(random() % 1000000);
      const std::string name = "Novel " + std::to_string(number) + ".epub";
      if (std::ranges::find(names, name) == names.end()) {
        Put(name);
        names.push_back(name);
      }
    }
    std::ranges::sort(names);
    return names;
  }

  void Press(Button button) {
    screen.OnInput({.button = button, .kind = InputEventKind::kPress});
    screen.OnInput({.button = button, .kind = InputEventKind::kRelease});
  }

  // Runs turns until the library has nothing to do. Each turn lists at most
  // sixteen entries of the folder.
  void Settle() {
    for (int turn = 0; turn < 50000; ++turn) {
      device.display.busy = false;
      screen.Tick();
      EXPECT_LE(shelf.Listed().size(), LibraryScreen::kMostListed);
      if (screen.Idle() || screen.Done() || screen.Resting()) {
        return;
      }
    }
    FAIL() << "library did not settle";
  }

  // The labels of the rows on the page shown.
  std::vector<std::string> Rows() const {
    std::vector<std::string> rows;
    const bn::reader::Menu::Page page = screen.List().ShownPage();
    for (std::size_t index = page.first; index < page.first + page.count; ++index) {
      rows.push_back(screen.List().Source().MenuTextAt(0, index).label);
    }
    return rows;
  }

  bn::test::viewer::Fixture device;
  bn::core::MemoryByteMap map{device.image};
  bn::reader::Desk desk{device.planes, device.clock, map};
  BookShelf shelf{device.storage, device.clock, device.stream};
  LibraryScreen screen{desk, shelf, device.storage, device.clock, device.stream};
  std::vector<std::string> books{"Emma.epub", "Persuasion.EPUB"};
};

// The labels of the books `names` from `first`, `count` of them.
std::vector<std::string> Labels(const std::vector<std::string>& names, std::size_t first, std::size_t count) {
  std::vector<std::string> labels;
  for (std::size_t index = first; index < first + count && index < names.size(); ++index) {
    labels.emplace_back(bn::reader::BookMenu::BookLabel(names[index]));
  }
  return labels;
}

// How many lines of black ink run across the whole page: the line under the
// title and, where a row is marked, the top and the bottom of its outline.
std::size_t WideLines(const Library& library) {
  std::size_t wide = 0;
  for (const bn::reader::GlyphPanel::Placed& placed : library.desk.panel.Glyphs()) {
    if (placed.kind == bn::reader::GlyphPanel::Placed::Kind::kInk && placed.ink == 3 && placed.x == 0 &&
        placed.width == library.desk.panel.PageWidth()) {
      ++wide;
    }
  }
  return wide;
}

TEST(LibraryScreen, QueuesPressesDuringRefreshAndReturnsTheChosenBook) {
  Library library;
  ASSERT_TRUE(library.desk.Start(library.device.stream, "library"));
  static_cast<void>(library.shelf.BeginOpen("Persuasion.EPUB"));
  library.screen.Enter(true, 8, false, true);
  library.Settle();
  EXPECT_EQ(library.screen.List().Mark(), 1U);
  EXPECT_EQ(library.screen.List().Source().MenuTextAt(0, 1).label, "Persuasion");
  library.Press(Button::kDown);
  library.Press(Button::kConfirm);
  library.Settle();
  EXPECT_TRUE(library.screen.Done());
  EXPECT_EQ(library.screen.Chosen(), "Emma.epub");
  EXPECT_FALSE(library.screen.Empty());
  EXPECT_TRUE(library.shelf.Listed().empty()) << "the library frees the names as it ends";
  EXPECT_TRUE(library.desk.panel.Glyphs().empty());
  EXPECT_EQ(library.desk.fonts.Held(), 0U);
}

TEST(LibraryScreen, ShowsTheTitleAuthorAndShareOfABookThatHasBeenOpened) {
  Library library;
  ASSERT_TRUE(library.desk.Start(library.device.stream, "library"));
  static_cast<void>(library.shelf.BeginOpen("Persuasion.EPUB"));
  // Its bundle was made on a computer, which recorded a time of its own.
  library.screen.Index().SetOpen({.name = "Persuasion.EPUB",
                                  .epub = {.bytes = 1, .modified = 1000},
                                  .row = {.known = true,
                                          .title = "Persuasion, a Novel",
                                          .author = "Jane Austen",
                                          .share = BookProgress::Share{.percent = 42, .exact = false}}});
  library.screen.Enter(true, 8, false, true);
  library.Settle();
  const auto row = [&library](std::size_t index) { return library.screen.List().Source().MenuTextAt(0, index); };
  EXPECT_EQ(row(0).label, "Emma");
  EXPECT_EQ(row(0).second, "");
  EXPECT_EQ(row(0).value, "New");
  EXPECT_EQ(row(1).label, "Persuasion, a Novel");
  EXPECT_EQ(row(1).second, "Jane Austen");
  EXPECT_TRUE(row(1).secondItalic);
  EXPECT_EQ(row(1).value, "~42%");
  EXPECT_FALSE(library.screen.Index().SaveDue());

  // A library that enters later, without the book open, reads it from the card.
  library.screen.Index().ForgetOpen();
  library.screen.Enter(false, 8, false, true);
  library.Settle();
  EXPECT_EQ(row(1).label, "Persuasion, a Novel");
  EXPECT_EQ(row(1).value, "~42%");
}

TEST(LibraryScreen, ShowsTheTitlesOfBooksNeverOpenedInItsFirstDrawing) {
  using Op = bn::test::FakeDisplay::Op;
  Library library;
  library.device.storage.Put("/books/Emma.epub", bn::test::EpubNamed("Emma, a Novel", "Jane Austen"));
  ASSERT_TRUE(library.desk.Start(library.device.stream, "library"));
  library.screen.Enter(false, 8, false, true);
  library.Settle();
  const auto row = [&library](std::size_t index) { return library.screen.List().Source().MenuTextAt(0, index); };
  EXPECT_EQ(row(0).label, "Emma, a Novel");
  EXPECT_EQ(row(0).second, "Jane Austen");
  EXPECT_EQ(row(0).value, "New");
  EXPECT_EQ(row(1).label, "Persuasion") << "its file is no EPUB, so the row shows the file's name";
  EXPECT_EQ(row(1).second, "");
  EXPECT_EQ(row(1).value, "New");
  EXPECT_EQ(library.device.display.Count(Op::kRefresh), 1U);
  EXPECT_TRUE(library.device.Said("library: read 2 titles in"));
  EXPECT_EQ(library.device.storage.OpenCount(), 0);

  // The index has both, so another visit opens neither book.
  library.screen.Index().ForgetOpen();
  library.device.storage.reads.clear();
  library.screen.Enter(false, 8, false, true);
  library.Settle();
  EXPECT_EQ(row(0).label, "Emma, a Novel");
  EXPECT_EQ(row(0).value, "New");
  EXPECT_TRUE(std::ranges::all_of(library.device.storage.reads,
                                  [](const auto& read) { return read.path == bn::reader::LibraryIndex::kPath; }));
}

TEST(LibraryScreen, ReadsTheTitleAgainWhereAnotherEpubHasTakenABooksPlace) {
  using Op = bn::test::FakeDisplay::Op;
  Library library;
  auto& storage = library.device.storage;
  storage.Put("/books/Emma.epub", bn::test::EpubNamed("Emma", "Jane Austen"));
  ASSERT_TRUE(library.desk.Start(library.device.stream, "library"));
  const auto visit = [&library, &storage] {
    library.screen.Index().ForgetOpen();
    storage.reads.clear();
    library.screen.Enter(false, 8, false, true);
    library.Settle();
  };
  const auto row = [&library](std::size_t index) { return library.screen.List().Source().MenuTextAt(0, index); };
  visit();
  ASSERT_EQ(row(0).label, "Emma");
  ASSERT_EQ(row(1).label, "Persuasion") << "its file is no EPUB";

  // The second was a damaged copy.
  storage.Put("/books/Emma.epub", bn::test::EpubNamed("Emma, Annotated", "Another Editor"));
  storage.Put("/books/Persuasion.EPUB", bn::test::EpubNamed("Persuasion, a Novel", "Jane Austen"));
  const std::size_t refreshes = library.device.display.Count(Op::kRefresh);
  visit();
  EXPECT_EQ(row(0).label, "Emma, Annotated");
  EXPECT_EQ(row(0).second, "Another Editor");
  EXPECT_EQ(row(0).value, "New");
  EXPECT_EQ(row(1).label, "Persuasion, a Novel");
  EXPECT_EQ(library.device.display.Count(Op::kRefresh), refreshes + 1) << "its first drawing has both";
  EXPECT_EQ(storage.Contents(std::string(bn::reader::LibraryIndex::kPath)).size(), 2U * bn::core::kSlotBytes);

  // The next visit opens neither book.
  visit();
  EXPECT_EQ(row(0).label, "Emma, Annotated");
  EXPECT_TRUE(std::ranges::all_of(storage.reads,
                                  [](const auto& read) { return read.path == bn::reader::LibraryIndex::kPath; }));
}

// A library of 40 books that each name a title, on a card where every read
// takes `readUs`.
struct TitledLibrary : Library {
  explicit TitledLibrary(std::uint64_t readUs) : names(PutMany(40)) {
    for (const std::string& name : names) {
      device.storage.Put("/books/" + name, bn::test::EpubNamed("The " + name, "Its Author"));
    }
    device.storage.onRead = [this, readUs](const auto&) { device.clock.now += readUs; };
    EXPECT_TRUE(desk.Start(device.stream, "library"));
  }
  std::vector<std::string> Titles(std::size_t first, std::size_t count) const {
    std::vector<std::string> titles;
    for (std::size_t index = first; index < first + count; ++index) {
      titles.push_back("The " + names[index]);
    }
    return titles;
  }
  std::vector<std::string> names;
};

TEST(LibraryScreen, DrawsThePageOnceMoreWhereItsTitlesTakeLong) {
  using Op = bn::test::FakeDisplay::Op;
  TitledLibrary library(70'000);
  library.screen.Enter(false, 8, false, true);
  auto& display = library.device.display;
  // Until the first page is on the panel.
  for (int turn = 0; turn < 1000 && display.Count(Op::kRefresh) == 0; ++turn) {
    library.screen.Tick();
  }
  ASSERT_EQ(display.Count(Op::kRefresh), 1U);
  const std::size_t rows = library.screen.List().ShownPage().count;
  const std::vector<std::string> first = library.Rows();
  EXPECT_EQ(first.front(), library.Titles(0, 1).front()) << "it waited for some";
  EXPECT_EQ(first.back(), Labels(library.names, rows - 1, 1).front()) << "and not for all";

  // It reads the others while the panel refreshes, and draws them together.
  for (int turn = 0; turn < 1000 && library.Rows() != library.Titles(0, rows); ++turn) {
    library.screen.Tick();
  }
  EXPECT_EQ(library.Rows(), library.Titles(0, rows));
  EXPECT_EQ(display.Count(Op::kRefresh), 1U);

  // The page does not wait for the titles of the books that it does not show.
  for (int turn = 0; turn < 1000 && display.Count(Op::kRefresh) == 1; ++turn) {
    display.busy = false;
    library.screen.Tick();
  }
  EXPECT_FALSE(library.device.Said("library: read")) << "there are more to read";
  library.Settle();
  EXPECT_TRUE(library.device.Said("library: read 24 titles in"));
  EXPECT_EQ(display.Count(Op::kRefresh), 2U);
}

TEST(LibraryScreen, ReadsTheTitlesOfTheOtherBooksItListedForTheNextPage) {
  using Op = bn::test::FakeDisplay::Op;
  TitledLibrary library(1000);
  library.screen.Enter(false, 8, false, true);
  library.Settle();
  const std::size_t rows = library.screen.List().ShownPage().count;
  ASSERT_LE(2 * rows, bn::reader::PartSpots::kMostRows);
  EXPECT_EQ(library.Rows(), library.Titles(0, rows));
  EXPECT_TRUE(library.device.Said("library: read 24 titles in"));
  library.device.storage.reads.clear();
  library.Press(Button::kRight);
  for (int turn = 0; turn < 1000 && library.device.display.Count(Op::kRefresh) == 1; ++turn) {
    library.device.display.busy = false;
    library.screen.Tick();
  }
  EXPECT_EQ(library.Rows(), library.Titles(rows, rows));
  EXPECT_EQ(library.device.storage.reads.size(), rows) << "a read of the index for each row, and of no book";
}

TEST(LibraryScreen, TakesAPressAndSleepBeforeItReadsMoreTitles) {
  using Op = bn::test::FakeDisplay::Op;
  for (const bool sleeps : {false, true}) {
    TitledLibrary library(70'000);
    library.screen.Enter(false, 8, false, true);
    for (int turn = 0; turn < 1000 && library.device.display.Count(Op::kRefresh) == 0; ++turn) {
      library.screen.Tick();
    }
    ASSERT_NE(library.Rows(), library.Titles(0, library.Rows().size())) << "there are more to read";
    library.device.storage.reads.clear();
    if (sleeps) {
      library.screen.Sleep();
    } else {
      library.Press(Button::kConfirm);
    }
    library.Settle();
    EXPECT_EQ(library.screen.Resting(), sleeps);
    EXPECT_EQ(library.screen.Done(), !sleeps);
    EXPECT_FALSE(std::ranges::any_of(library.device.storage.reads,
                                     [](const auto& read) { return read.path.starts_with("/books/"); }));
    EXPECT_EQ(library.device.storage.OpenCount(), 0);
  }
}

TEST(LibraryScreen, KeepsNothingOfABookThatTheCardFailedToRead) {
  TitledLibrary library(1000);
  library.device.storage.onRead = [&library](const auto& read) {
    library.device.storage.failReads = read.path.ends_with(library.names[1]);
  };
  library.screen.Enter(false, 8, false, true);
  library.Settle();
  EXPECT_TRUE(library.device.Said("library: the card failed as the library read a title"));
  EXPECT_EQ(library.Rows()[0], library.Titles(0, 1).front());
  EXPECT_EQ(library.Rows()[1], Labels(library.names, 1, 1).front());

  // The next visit reads it.
  library.device.storage.onRead = {};
  library.device.storage.failReads = false;
  library.screen.Enter(false, 8, false, true);
  library.Settle();
  EXPECT_EQ(library.Rows()[1], library.Titles(1, 1).front());
}

TEST(LibraryScreen, SaysThatABookIsFinishedOnlyWhereItsShareIsExact) {
  bn::reader::LibraryList list;
  const std::vector<ListedBook> books = {
      {.name = "a.epub"}, {.name = "b.epub"}, {.name = "c.epub"}, {.name = "d.epub"}};
  list.Set(books.size(), 0, books, std::nullopt);
  const std::vector<bn::reader::BookRow> rows = {
      {.known = true, .share = BookProgress::Share{.percent = 100, .exact = true}},
      {.known = true, .share = BookProgress::Share{.percent = 100, .exact = false}},
      {.known = true, .share = BookProgress::Share{.percent = 0, .exact = true}},
      {.known = true}};
  list.UseRows(0, rows);
  EXPECT_EQ(list.MenuTextAt(0, 0).value, "Finished");
  EXPECT_EQ(list.MenuTextAt(0, 1).value, "~100%");
  EXPECT_EQ(list.MenuTextAt(0, 2).value, "0%");
  EXPECT_EQ(list.MenuTextAt(0, 3).value, "");
  EXPECT_EQ(list.MenuTextAt(0, 3).label, "d");  // Without a title, the file's name.
}

TEST(LibraryScreen, DoesNotCallABookNewWhereItCouldNotReadTheIndex) {
  bn::reader::LibraryList list;
  const std::vector<ListedBook> books = {{.name = "a.epub"}, {.name = "b.epub"}};
  list.Set(books.size(), 0, books, std::nullopt);
  EXPECT_EQ(list.MenuTextAt(0, 0).value, "");
  const std::vector<bn::reader::BookRow> rows = {{.isNew = true}, {}};
  list.UseRows(0, rows);
  EXPECT_EQ(list.MenuTextAt(0, 0).value, "New");
  EXPECT_EQ(list.MenuTextAt(0, 1).value, "");
  EXPECT_EQ(list.MenuTextAt(0, 1).label, "b");
}

TEST(LibraryScreen, SavesTheOpenBooksRowBeforeItSleeps) {
  Library library;
  ASSERT_TRUE(library.desk.Start(library.device.stream, "library"));
  static_cast<void>(library.shelf.BeginOpen("Emma.epub"));
  library.screen.Index().SetOpen({.name = "Emma.epub", .row = {.known = true, .title = "Emma"}});
  library.screen.Enter(true, 8, false, true);
  for (int turn = 0; turn < 1000 && library.screen.Listings() != 0 && !library.screen.Index().SaveDue(); ++turn) {
    library.screen.Tick();
  }
  ASSERT_TRUE(library.screen.Index().SaveDue());
  library.screen.Sleep();
  library.Settle();
  EXPECT_TRUE(library.screen.Resting());
  EXPECT_TRUE(library.device.storage.Has(std::string(bn::reader::LibraryIndex::kPath)));
}

TEST(LibraryScreen, SavesTheOpenBooksRowWhenItSleepsBeforeItHasListedTheBooks) {
  Library library;
  ASSERT_TRUE(library.desk.Start(library.device.stream, "library"));
  static_cast<void>(library.shelf.BeginOpen("Emma.epub"));
  library.screen.Index().SetOpen({.name = "Emma.epub", .row = {.known = true, .title = "Emma"}});
  library.screen.Enter(true, 8, false, true);
  library.screen.Sleep();
  library.Settle();
  EXPECT_TRUE(library.screen.Resting());
  EXPECT_TRUE(library.device.storage.Has(std::string(bn::reader::LibraryIndex::kPath)));
}

TEST(LibraryScreen, OnlyOffersBackWithAnOpenBook) {
  Library library;
  ASSERT_TRUE(library.desk.Start(library.device.stream, "library"));
  static_cast<void>(library.shelf.BeginOpen("Emma.epub"));
  library.screen.Enter(true, 8, true, false);
  library.Settle();
  EXPECT_TRUE(library.screen.Spots().parts.Has(bn::reader::PartSpots::Part::kBack));
  library.Press(Button::kBack);
  library.Settle();
  ASSERT_TRUE(library.screen.Done());
  EXPECT_FALSE(library.screen.Chosen());

  library.screen.Enter(false, 8, true, false);
  library.Settle();
  EXPECT_FALSE(library.screen.Spots().parts.Has(bn::reader::PartSpots::Part::kBack));
  library.Press(Button::kBack);
  library.Settle();
  ASSERT_TRUE(library.screen.Idle());
  EXPECT_FALSE(library.screen.Done());
  const auto& parts = library.screen.Spots().parts;
  ASSERT_GE(parts.count, 2U);
  const auto y = (parts.rows[1].top + parts.rows[1].bottom) * 500 / library.desk.panel.PageHeight();
  library.screen.OnInput({.kind = InputEventKind::kTouch, .across = 20, .down = static_cast<std::uint16_t>(y)});
  library.screen.OnInput({.kind = InputEventKind::kTouchLift, .across = 500, .down = static_cast<std::uint16_t>(y)});
  library.Settle();
  ASSERT_FALSE(library.screen.Done());
  library.screen.OnInput({.kind = InputEventKind::kTouch, .across = 500, .down = static_cast<std::uint16_t>(y)});
  library.Settle();
  EXPECT_TRUE(library.screen.Done());
  EXPECT_EQ(library.screen.Chosen(), "Persuasion.EPUB");
}

TEST(LibraryScreen, SwipingRightReturnsToTheOpenBookWithoutChoosingARow) {
  Library library;
  ASSERT_TRUE(library.desk.Start(library.device.stream, "library"));
  static_cast<void>(library.shelf.BeginOpen("Emma.epub"));
  library.screen.Enter(true, 8, true, false);
  library.Settle();
  ASSERT_TRUE(library.screen.Spots().parts.Has(bn::reader::PartSpots::Part::kBack));
  library.screen.OnInput({.kind = InputEventKind::kTouch, .across = 20, .down = 210});
  library.screen.OnInput({.kind = InputEventKind::kTouchLift, .across = 600, .down = 220});
  library.Settle();
  ASSERT_TRUE(library.screen.Done());
  EXPECT_FALSE(library.screen.Chosen());
}

TEST(LibraryScreen, HidesTheMarkAtATouchAndShowsItAtAPressEvenWhereNeitherDoesAnythingElse) {
  using Op = bn::test::FakeDisplay::Op;
  Library library;
  ASSERT_TRUE(library.desk.Start(library.device.stream, "library"));
  library.screen.Enter(false, 8, false, false);
  library.Settle();
  const auto& display = library.device.display;
  EXPECT_EQ(WideLines(library), 3U);
  EXPECT_EQ(display.Count(Op::kRefresh), 1U);

  // The title bar has nothing for a finger to choose without an open book.
  const auto touchTheTitle = [&library] {
    library.screen.OnInput({.kind = InputEventKind::kTouch, .across = 900, .down = 5});
    library.screen.OnInput({.kind = InputEventKind::kTouchLift, .across = 900, .down = 5});
    library.Settle();
  };
  touchTheTitle();
  EXPECT_EQ(WideLines(library), 1U);
  EXPECT_EQ(display.Count(Op::kRefresh), 2U);
  touchTheTitle();
  EXPECT_EQ(display.Count(Op::kRefresh), 2U);

  // Nor has Back anywhere to go.
  library.Press(Button::kBack);
  library.Settle();
  EXPECT_EQ(WideLines(library), 3U);
  EXPECT_EQ(display.Count(Op::kRefresh), 3U);
  library.Press(Button::kBack);
  library.Settle();
  EXPECT_EQ(display.Count(Op::kRefresh), 3U);
  EXPECT_FALSE(library.screen.Done());
}

TEST(LibraryScreen, KeepsTheOldestPressesWhenMoreComeThanItKeeps) {
  Library library;
  const auto names = library.PutMany(60);
  ASSERT_TRUE(library.desk.Start(library.device.stream, "library"));
  library.screen.Enter(false, 8, false, true);
  for (int press = 0; press < 20; ++press) {
    library.Press(press < 16 ? Button::kDown : Button::kUp);
  }
  library.Settle();
  EXPECT_EQ(library.screen.List().Mark(), 16U);
}

TEST(LibraryScreen, HandsOnThePressesAfterAChoiceAndNoSwipe) {
  using enum InputEventKind;
  Library library;
  library.PutMany(60);
  ASSERT_TRUE(library.desk.Start(library.device.stream, "library"));
  static_cast<void>(library.shelf.BeginOpen("Emma.epub"));
  library.screen.Enter(true, 8, true, false);
  library.Settle();
  library.screen.OnInput({.timeUs = 10, .button = Button::kBack, .kind = kPress});
  library.screen.OnInput({.timeUs = 20, .kind = kTouch, .across = 500, .down = 600});
  library.screen.OnInput({.timeUs = 21, .kind = kTouchLift, .across = 500, .down = 300});
  library.screen.OnInput({.timeUs = 30, .kind = kTouch, .across = 700, .down = 800});
  library.screen.OnInput({.timeUs = 31, .kind = kTouchLift, .across = 700, .down = 800});
  library.screen.OnInput({.timeUs = 40, .button = Button::kDown, .kind = kPress});
  library.Settle();
  ASSERT_TRUE(library.screen.Done());
  EXPECT_FALSE(library.screen.Chosen());
  EXPECT_EQ(library.screen.LastInput().timeUs, 10U);
  EXPECT_EQ(library.screen.LastInput().button, Button::kBack);
  EXPECT_EQ(library.screen.LastInput().kind, kPress);
  const auto tap = library.screen.NextInput().value_or(bn::core::InputEvent{});
  EXPECT_EQ(tap.timeUs, 30U);
  EXPECT_EQ(tap.kind, kTouch);
  EXPECT_EQ(tap.across, 700U);
  EXPECT_EQ(tap.down, 800U);
  const auto press = library.screen.NextInput().value_or(bn::core::InputEvent{});
  EXPECT_EQ(press.timeUs, 40U);
  EXPECT_EQ(press.button, Button::kDown);
  EXPECT_EQ(press.kind, kPress);
  EXPECT_FALSE(library.screen.NextInput());
}

TEST(LibraryScreen, QueuesOneTurnPerSwipeAndStopsAtTheEnds) {
  using enum InputEventKind;
  Library library;
  const auto names = library.PutMany(60);
  ASSERT_TRUE(library.desk.Start(library.device.stream, "library"));
  library.screen.Enter(false, 8, true, false);
  library.Settle();
  const auto& spots = library.screen.Spots();
  const auto rows = spots.parts.count;
  ASSERT_GT(rows, 0U);
  ASSERT_LT(2 * rows, names.size());
  const auto swipe = [&library](std::uint16_t from, std::uint16_t to) {
    library.screen.OnInput({.kind = kTouch, .across = 500, .down = from});
    library.screen.OnInput({.kind = kTouchMove, .across = 500, .down = to});
    library.screen.OnInput({.kind = kTouchLift, .across = 500, .down = to});
  };
  swipe(600, 300);
  swipe(600, 300);
  library.Settle();
  ASSERT_FALSE(library.screen.Done());
  EXPECT_EQ(spots.first, 2 * rows);
  EXPECT_EQ(library.Rows(), Labels(names, 2 * rows, rows));
  swipe(300, 600);
  library.Settle();
  EXPECT_EQ(spots.first, rows);
  for (std::size_t first = 2 * rows; first < names.size(); first += rows) {
    swipe(600, 300);
    library.Settle();
    ASSERT_EQ(spots.first, first);
  }
  ASSERT_FALSE(spots.parts.Has(bn::reader::PartSpots::Part::kLater));
  const auto last = spots.first;
  swipe(600, 300);
  library.Settle();
  EXPECT_EQ(spots.first, last);
  EXPECT_EQ(library.Rows(), Labels(names, last, rows));
  EXPECT_FALSE(library.screen.Done());
}

TEST(LibraryScreen, ShowsTheSleepBandOnceBeforePuttingThePanelToSleep) {
  using Op = bn::test::FakeDisplay::Op;
  Library library;
  ASSERT_TRUE(library.desk.Start(library.device.stream, "library"));
  static_cast<void>(library.shelf.BeginOpen("Emma.epub"));
  library.screen.Enter(true, 8, false, true);
  library.Settle();
  const auto& display = library.device.display;
  const auto awake = display.shownLevels;
  const auto refreshes = display.Count(Op::kRefresh);

  library.screen.Sleep();
  library.screen.Tick();
  EXPECT_FALSE(library.screen.Resting());
  EXPECT_EQ(display.Count(Op::kSleep), 0U);
  library.screen.Sleep();
  library.Press(Button::kConfirm);
  library.Settle();
  EXPECT_TRUE(library.screen.Resting());
  EXPECT_FALSE(library.screen.Chosen());
  EXPECT_NE(display.shownLevels, awake);
  EXPECT_EQ(display.Count(Op::kRefresh), refreshes + 1);
  EXPECT_EQ(display.Count(Op::kSleep), 1U);
  EXPECT_EQ(display.refused, 0);
}

TEST(LibraryScreen, CanRestIfTheSleepBandFailsToRefresh) {
  Library library;
  ASSERT_TRUE(library.desk.Start(library.device.stream, "library"));
  static_cast<void>(library.shelf.BeginOpen("Emma.epub"));
  library.screen.Enter(true, 8, false, true);
  library.Settle();
  library.device.display.failWrites = true;
  library.screen.Sleep();
  library.Settle();
  EXPECT_TRUE(library.screen.Resting());
  EXPECT_FALSE(library.screen.WorkWaiting());
}

TEST(LibraryScreen, PagesThroughALongListAndSleepsWithoutChoosing) {
  Library library;
  library.PutMany(40);
  ASSERT_TRUE(library.desk.Start(library.device.stream, "library"));
  library.screen.Enter(false, 8, false, false);
  library.Settle();
  const std::size_t second = library.screen.Spots().after;
  ASSERT_GT(second, 0U);
  library.Press(Button::kRight);
  library.Settle();
  EXPECT_EQ(library.screen.List().Mark(), second);
  library.Press(Button::kConfirm);
  library.screen.Sleep();
  library.Settle();
  EXPECT_TRUE(library.screen.Resting());
  EXPECT_FALSE(library.screen.Chosen());
}

TEST(LibraryScreen, ShowsEachPageOfAThousandBooksAndListsTheFolderAtMostOnceForEach) {
  Library library;
  const std::vector<std::string> names = library.PutMany(1000);
  ASSERT_TRUE(library.desk.Start(library.device.stream, "library"));
  library.screen.Enter(false, 8, false, false);
  library.Settle();
  ASSERT_EQ(library.screen.List().Source().MenuCount(0), names.size());
  const std::size_t pages = library.screen.List().ShownPage().pages;
  ASSERT_GT(pages, 10U);
  EXPECT_EQ(library.screen.Listings(), 1U);

  // Forward through every page and on to the first again, as Right turns them.
  for (std::size_t turn = 1; turn <= pages; ++turn) {
    const bn::reader::Menu::Page page = library.screen.List().ShownPage();
    EXPECT_EQ(page.number, turn - 1);
    EXPECT_EQ(library.Rows(), Labels(names, page.first, page.count)) << "page " << page.number;
    library.Press(Button::kRight);
    library.Settle();
    EXPECT_LE(library.screen.Listings(), 1 + turn);
  }
  EXPECT_EQ(library.screen.List().ShownPage().number, 0U);

  // Back to the last book with Up, and back through every page with Left.
  library.Press(Button::kUp);
  library.Settle();
  EXPECT_EQ(library.screen.List().Mark(), names.size() - 1);
  for (std::size_t turn = 0; turn < pages; ++turn) {
    const bn::reader::Menu::Page page = library.screen.List().ShownPage();
    EXPECT_EQ(page.number, pages - 1 - turn);
    EXPECT_EQ(library.Rows(), Labels(names, page.first, page.count)) << "page " << page.number;
    library.Press(Button::kLeft);
    library.Settle();
  }

  // Down from the last row of the last page shows the first page again.
  const bn::reader::Menu::Page last = library.screen.List().ShownPage();
  ASSERT_EQ(last.number, pages - 1);
  for (std::size_t row = library.screen.List().Mark() - last.first; row < last.count; ++row) {
    library.Press(Button::kDown);
    library.Settle();
  }
  EXPECT_EQ(library.screen.List().Mark(), 0U);
  EXPECT_EQ(library.Rows(), Labels(names, 0, library.screen.List().ShownPage().count));
}

TEST(LibraryScreen, OpensWithTheMarkOnTheOpenBookFarDownTheList) {
  Library library;
  const std::vector<std::string> names = library.PutMany(1000);
  ASSERT_TRUE(library.desk.Start(library.device.stream, "library"));
  static_cast<void>(library.shelf.BeginOpen(names[677]));
  library.screen.Enter(true, 8, false, false);
  library.Settle();
  EXPECT_EQ(library.screen.Listings(), 1U);
  EXPECT_EQ(library.screen.List().Mark(), 677U);
  const bn::reader::Menu::Page page = library.screen.List().ShownPage();
  EXPECT_EQ(library.Rows(), Labels(names, page.first, page.count));
  EXPECT_TRUE(library.screen.List().Source().MenuItemAt(0, 677).current);
  library.Press(Button::kConfirm);
  library.Settle();
  EXPECT_EQ(library.screen.Chosen(), names[677]);

  // Where the open book has gone, the library shows the first page.
  ASSERT_EQ(library.device.storage.Remove("/books/" + names[677]), bn::core::StorageStatus::kOk);
  std::vector<std::string> left = names;
  left.erase(left.begin() + 677);
  library.screen.Enter(true, 8, false, false);
  library.Settle();
  EXPECT_EQ(library.screen.List().Mark(), 0U);
  EXPECT_EQ(library.Rows(), Labels(left, 0, library.screen.List().ShownPage().count));
}

TEST(LibraryScreen, FindsTheOpenBookInOneListingWhenOnlyTheCaseOfItsNameHasChanged) {
  Library library;
  library.PutMany(100);
  library.Put("Zebra.EPUB");
  for (int book = 0; book < 50; ++book) {
    library.Put("a" + std::to_string(book) + ".epub");
  }
  ASSERT_TRUE(library.desk.Start(library.device.stream, "library"));
  static_cast<void>(library.shelf.BeginOpen("zebra.epub"));
  library.screen.Enter(true, 8, false, false);
  library.Settle();
  EXPECT_EQ(library.screen.Listings(), 1U);
  EXPECT_EQ(library.screen.List().Mark(), 150U);
  library.Press(Button::kConfirm);
  library.Settle();
  EXPECT_EQ(library.screen.Chosen(), "Zebra.EPUB");
}

TEST(LibraryScreen, PrefersAnExactMatchAndLeavesAmbiguousSpellingsUnmarked) {
  Library library;
  library.Put("PERSUASION.epub");
  ASSERT_TRUE(library.desk.Start(library.device.stream, "library"));
  static_cast<void>(library.shelf.BeginOpen("persuasion.epub"));
  library.screen.Enter(true, 8, false, false);
  library.Settle();
  EXPECT_FALSE(library.shelf.OpenPlace());
  library.Press(Button::kBack);
  library.Settle();
  library.Put("persuasion.epub");
  library.screen.Enter(true, 8, false, false);
  library.Settle();
  EXPECT_EQ(library.screen.List().Mark(), 3U);
}

TEST(LibraryScreen, ShowsANoteWhereTheCardFailsAsItTurnsAPage) {
  Library library;
  library.PutMany(100);
  ASSERT_TRUE(library.desk.Start(library.device.stream, "library"));
  library.screen.Enter(false, 8, false, false);
  library.Settle();
  // Turn pages until one needs the folder listed again.
  library.device.storage.failListingAfter = 30;
  for (int turn = 0; turn < 10 && library.screen.Listings() == 1; ++turn) {
    library.Press(Button::kRight);
    library.Settle();
  }
  ASSERT_EQ(library.screen.Listings(), 2U);
  EXPECT_FALSE(library.screen.Done());
  EXPECT_EQ(library.screen.List().Source().MenuCount(0), 0U);
  EXPECT_EQ(library.device.storage.directoryOpens, library.device.storage.directoryCloses);
  library.Press(Button::kConfirm);
  library.Settle();
  EXPECT_TRUE(library.screen.Done());
  EXPECT_TRUE(library.screen.Empty());
  EXPECT_FALSE(library.screen.Chosen());
}

TEST(LibraryScreen, ClosesTheFolderWhenItSleepsWhileItListsTheBooks) {
  Library library;
  library.PutMany(1000);
  ASSERT_TRUE(library.desk.Start(library.device.stream, "library"));
  library.screen.Enter(false, 8, false, false);
  library.screen.Tick();
  EXPECT_EQ(library.device.storage.directoryOpens, 1);
  EXPECT_EQ(library.device.storage.directoryCloses, 0);
  library.screen.Sleep();
  library.Settle();
  EXPECT_TRUE(library.screen.Resting());
  EXPECT_EQ(library.device.storage.directoryCloses, 1);
}

}  // namespace
