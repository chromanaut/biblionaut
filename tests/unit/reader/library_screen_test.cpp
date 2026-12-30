#include "library/library_screen.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <random>
#include <span>
#include <string>
#include <utility>
#include <vector>

#include "app/app.h"
#include "books/book_progress.h"
#include "books/book_shelf.h"
#include "books/card_paths.h"
#include "books/library_index.h"
#include "books/library_place.h"
#include "books/listed_book.h"
#include "books/page_pictures.h"
#include "books/reading_order.h"
#include "books/trace_ids.h"
#include "bundle_builder.h"
#include "core/block_file.h"
#include "core/byte_map.h"
#include "core/display.h"
#include "core/input.h"
#include "core/slot_file.h"
#include "core/storage.h"
#include "core/trace.h"
#include "epub/bundle.h"
#include "input_fakes.h"
#include "job_fakes.h"
#include "library/library_tabs.h"
#include "picture_books.h"
#include "reader/page_memory.h"
#include "test_books.h"
#include "trace_fakes.h"
#include "ui/desk.h"
#include "ui/glyph_panel.h"
#include "ui/menu.h"
#include "ui/part_spots.h"
#include "ui/row_picture.h"
#include "viewer_fixture.h"

namespace {

using bn::core::Button;
using bn::core::InputEventKind;
using bn::reader::BookProgress;
using bn::reader::BookShelf;
using bn::reader::LibraryPlace;
using bn::reader::LibraryScreen;
using bn::reader::LibraryTab;
using bn::reader::ListedBook;
using bn::ui::RowPicture;
using bn::ui::RowPictureSize;

// The viewer's fixture with a panel of another size.
struct SizedDevice : bn::test::viewer::Fixture {
  explicit SizedDevice(bn::core::DisplaySize size) { display.Resize(size); }
};

constexpr bn::core::DisplaySize kSmallPanel{.width = 240, .height = 400};
// The X4's panel, on which the open book and several others fit.
constexpr bn::core::DisplaySize kTallPanel{.width = 480, .height = 800};

struct Library {
  explicit Library(bn::core::DisplaySize panel = kSmallPanel) : device(panel) {
    for (const std::string& book : books) {
      Put(book);
    }
  }

  void Put(const std::string& book) { device.storage.Put("/books/" + book, {1}); }

  // Adds books with random names until the card has `count` books. Returns all
  // the names, sorted.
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
  // Passes an event of a finger to the library, at the current time.
  void Finger(InputEventKind kind, std::uint16_t across, std::uint16_t down) {
    screen.OnInput({.timeUs = device.clock.now, .kind = kind, .across = across, .down = down});
  }

  // Finishes the panel's refresh, and then runs a turn. If no work is waiting,
  // the clock advances by the application's pause.
  void Turn() {
    device.display.busy = false;
    screen.Tick();
    if (!screen.WorkWaiting()) {
      device.clock.now += bn::reader::App::kTurnPauseUs;
    }
  }

  // Runs turns until the library is idle, done, or asleep.
  void Settle() {
    for (int turn = 0; turn < 50000; ++turn) {
      Turn();
      EXPECT_LE(shelf.Listed().size(), LibraryScreen::kMostListed);
      if (screen.Idle() || screen.Done() || screen.Resting()) {
        return;
      }
    }
    FAIL() << "library did not settle";
  }

  // Returns the labels of the rows on the page shown.
  std::vector<std::string> Rows() const {
    std::vector<std::string> rows;
    const bn::ui::Menu::Page page = screen.List().ShownPage();
    for (std::size_t index = page.first; index < page.first + page.count; ++index) {
      rows.push_back(screen.List().Source().MenuTextAt(0, index).label);
    }
    return rows;
  }

  SizedDevice device;
  bn::core::MemoryByteMap map{device.image};
  bn::ui::Desk desk{device.planes, device.clock, map};
  BookShelf shelf{device.storage, device.clock, device.stream};
  LibraryScreen screen{desk, shelf, device.storage, device.clock, device.stream};
  std::vector<std::string> books{"Emma.epub", "Persuasion.EPUB"};
};

// Returns the labels of `count` books of `names`, from `first`.
std::vector<std::string> Labels(const std::vector<std::string>& names, std::size_t first, std::size_t count) {
  std::vector<std::string> labels;
  for (std::size_t index = first; index < first + count && index < names.size(); ++index) {
    labels.emplace_back(bn::reader::BookLabel(names[index]));
  }
  return labels;
}

// Returns how many black lines are as wide as the page: the line under the
// title and, if a row has the mark, the top and the bottom of its outline.
std::size_t WideLines(const Library& library) {
  std::size_t wide = 0;
  for (const bn::ui::GlyphPanel::Placed& placed : library.desk.panel.Glyphs()) {
    if (placed.kind == bn::ui::GlyphPanel::Placed::Kind::kInk && placed.ink == 3 && placed.x == 0 &&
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
  library.screen.Enter(true, 8, true);
  library.Settle();
  EXPECT_EQ(library.screen.List().Mark(), 0U);
  EXPECT_EQ(library.Rows(), (std::vector<std::string>{"Persuasion", "Emma"}));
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
  // The bundle was made on a computer, so its time differs from the listing's.
  library.screen.Index().SetOpen({.name = "Persuasion.EPUB",
                                  .epub = {.bytes = 1, .modified = 1000},
                                  .row = {.known = true,
                                          .title = "Persuasion, a Novel",
                                          .author = "Jane Austen",
                                          .share = BookProgress::Share{.percent = 42, .exact = false}}},
                                 "Chapter 7");
  library.screen.Enter(true, 8, true);
  library.Settle();
  const auto row = [&library](std::size_t index) { return library.screen.List().Source().MenuTextAt(0, index); };
  EXPECT_EQ(row(0).label, "Persuasion, a Novel");
  EXPECT_EQ(row(0).second, "Jane Austen");
  EXPECT_EQ(row(0).third, "Chapter 7");
  EXPECT_TRUE(row(0).secondItalic);
  EXPECT_EQ(row(0).value, "~42%");
  EXPECT_EQ(row(0).percent, 42);
  EXPECT_EQ(row(1).label, "Emma");
  EXPECT_EQ(row(1).second, "");
  EXPECT_EQ(row(1).value, "New");
  EXPECT_EQ(row(1).third, "");
  EXPECT_EQ(row(1).percent, std::nullopt);
  EXPECT_FALSE(library.screen.Index().SaveDue());

  // At a later visit without an open book, the row comes from the card.
  library.screen.Index().ForgetOpen();
  library.screen.Enter(false, 8, true);
  library.Settle();
  EXPECT_EQ(row(0).label, "Persuasion, a Novel");
  EXPECT_EQ(row(0).third, "");
  EXPECT_EQ(row(0).value, "~42%");
  EXPECT_FALSE(library.screen.List().Source().MenuItemAt(0, 0).current);
}

TEST(LibraryScreen, GivesOnlyTheOpenBooksRowRoomForItsPartAndABarWhateverIsKnownOfIt) {
  // The menu divides the list into pages before the library has read the rows.
  bn::reader::LibraryList list;
  const std::vector<ListedBook> books{{.name = "Emma.epub"}, {.name = "Persuasion.epub"}};
  const std::vector<bn::reader::BookRow> rows{
      {.known = true, .title = "Emma", .share = BookProgress::Share{.percent = 42, .exact = true}},
      {.known = true, .title = "Persuasion", .share = BookProgress::Share{.percent = 8, .exact = true}}};
  for (const bool open : {true, false}) {
    list.Set(2, 0, books, open);
    list.UseRows(0, {});
    for (const bool known : {false, true}) {
      if (known) {
        list.UseRows(0, rows);
        list.UsePart("Volume I");
      }
      EXPECT_TRUE(list.MenuItemAt(0, 0).second);
      EXPECT_EQ(list.MenuItemAt(0, 0).third, open);
      EXPECT_EQ(list.MenuItemAt(0, 0).bar, open);
      EXPECT_FALSE(list.MenuItemAt(0, 1).third);
      EXPECT_FALSE(list.MenuItemAt(0, 1).bar);
    }
  }
}

// Returns the heading and its detail for each of the first `count` rows, or an
// empty text for a row without a heading.
std::vector<std::string> Headings(const Library& library, std::size_t count) {
  std::vector<std::string> headings;
  const bn::ui::MenuSource& list = library.screen.List().Source();
  for (std::size_t index = 0; index < count; ++index) {
    const bn::ui::MenuHeading heading = list.MenuHeadingAt(0, index);
    headings.push_back(list.MenuItemAt(0, index).heading ? heading.text + ": " + heading.detail : "");
  }
  return headings;
}

TEST(LibraryScreen, PutsTheOpenBookUnderAHeadingOfItsOwn) {
  Library library;
  library.Put("Zuleika.epub");
  ASSERT_TRUE(library.desk.Start(library.device.stream, "library"));
  static_cast<void>(library.shelf.BeginOpen("Persuasion.EPUB"));
  library.screen.Enter(true, 8, true);
  library.Settle();
  // The open book's row is higher than the others, so the third row does not
  // fit on this small page.
  EXPECT_EQ(library.Rows(), (std::vector<std::string>{"Persuasion", "Emma"}));
  EXPECT_EQ(Headings(library, 3), (std::vector<std::string>{"Continue: 3 books", "All books: Recent first", ""}));
  EXPECT_TRUE(library.screen.List().Source().MenuItemAt(0, 0).current);
  EXPECT_FALSE(library.screen.List().Source().MenuItemAt(0, 1).current);

  // Without an open book, the list has no headings.
  library.screen.Enter(false, 8, true);
  library.Settle();
  EXPECT_EQ(library.Rows(), (std::vector<std::string>{"Emma", "Persuasion", "Zuleika"}));
  EXPECT_EQ(Headings(library, 3), (std::vector<std::string>{"", "", ""}));

  // The list also has no headings if the open book's EPUB is gone.
  ASSERT_EQ(library.device.storage.Remove("/books/Persuasion.EPUB"), bn::core::StorageStatus::kOk);
  library.screen.Enter(true, 8, true);
  library.Settle();
  EXPECT_EQ(Headings(library, 2), (std::vector<std::string>{"", ""}));

  // With only one book on the card, there is no second heading.
  ASSERT_EQ(library.device.storage.Remove("/books/Emma.epub"), bn::core::StorageStatus::kOk);
  static_cast<void>(library.shelf.BeginOpen("Zuleika.epub"));
  library.screen.Enter(true, 8, true);
  library.Settle();
  EXPECT_EQ(Headings(library, 1), (std::vector<std::string>{"Continue: 1 book"}));
}

TEST(LibraryScreen, ShowsTheBookReadLastAsTheOpenBookWhereTheShelfHasNoneOpen) {
  for (const Button button : {Button::kConfirm, Button::kBack}) {
    Library library;
    library.Put("Zuleika.epub");
    ASSERT_TRUE(library.desk.Start(library.device.stream, "library"));
    library.screen.Enter(false, 8, true, {.name = "Zuleika.epub", .part = "The River"});
    library.Settle();
    EXPECT_EQ(library.screen.List().Source().MenuTextAt(0, 0).third, "The River");
    EXPECT_EQ(library.screen.List().Source().MenuTextAt(0, 1).third, "");
    EXPECT_EQ(library.screen.List().Mark(), 0U);
    EXPECT_EQ(library.Rows(), (std::vector<std::string>{"Zuleika", "Emma"}));
    EXPECT_EQ(Headings(library, 3), (std::vector<std::string>{"Continue: 3 books", "All books: Recent first", ""}));
    EXPECT_TRUE(library.shelf.Name().empty());
    library.Press(button);
    library.Settle();
    ASSERT_TRUE(library.screen.Done());
    // For Back, Chosen() returns nothing, and the screen switcher opens the
    // last book.
    EXPECT_EQ(library.screen.Chosen(),
              button == Button::kConfirm ? std::optional<std::string_view>("Zuleika.epub") : std::nullopt);
  }
}

// Simulates a reader who leaves `book` for the library.
void ReadAndLeave(Library& library, const std::string& book) {
  static_cast<void>(library.shelf.BeginOpen(book));
  library.screen.Index().SetOpen({.name = book,
                                  .epub = {.bytes = 1},
                                  .row = {.known = true,
                                          .title = bn::reader::BookLabel(book),
                                          .share = BookProgress::Share{.percent = 10, .exact = true}}});
  library.screen.Enter(true, 8, false);
  library.Settle();
}

TEST(LibraryScreen, ListsTheBooksReadLastBeforeTheOthersOnEveryPage) {
  Library library;
  const std::vector<std::string> names = library.PutMany(100);
  ASSERT_TRUE(library.desk.Start(library.device.stream, "library"));
  // Read more books than a listing holds, and then the first of them again.
  std::vector<std::string> order;
  for (std::size_t read = 0; read < 41; ++read) {
    const std::string& book = names[((read % 40) * 7) % names.size()];
    ReadAndLeave(library, book);
    std::erase(order, book);
    order.insert(order.begin(), book);
    ASSERT_EQ(library.screen.Listings(), 1U);
    ASSERT_EQ(library.screen.List().Mark(), 0U);
    ASSERT_EQ(library.Rows().front(), Labels(order, 0, 1).front());
  }
  for (const std::string& name : names) {
    if (std::ranges::find(order, name) == order.end()) {
      order.push_back(name);
    }
  }

  // Turn forward through every page, and then back.
  const std::size_t pages = library.screen.List().ShownPage().pages;
  ASSERT_GT(pages, 4U);
  for (const Button button : {Button::kRight, Button::kLeft}) {
    for (std::size_t turn = 0; turn < pages; ++turn) {
      const bn::ui::Menu::Page page = library.screen.List().ShownPage();
      EXPECT_EQ(library.Rows(), Labels(order, page.first, page.count)) << "page " << page.number;
      for (std::size_t at = page.first; at < page.first + page.count; ++at) {
        EXPECT_EQ(library.screen.List().Source().MenuTextAt(0, at).value, at < 40 ? "10%" : "New") << at;
      }
      library.Press(button);
      library.Settle();
    }
    EXPECT_EQ(library.screen.List().ShownPage().number, 0U);
  }
  EXPECT_LE(library.screen.Listings(), 2 * pages);

  // Without an open book, the book read last is still first.
  library.screen.Index().ForgetOpen();
  library.screen.Enter(false, 8, false);
  library.Settle();
  EXPECT_EQ(library.Rows(), Labels(order, 0, library.screen.List().ShownPage().count));
  EXPECT_EQ(library.screen.Order().Count(), 40U);
  library.Press(Button::kConfirm);
  library.Settle();
  ASSERT_TRUE(library.screen.Done());
  EXPECT_EQ(library.screen.Order().Count(), 0U) << "the library frees the order as it ends";
}

TEST(LibraryScreen, DrawsItsFirstPageAfterOnePassOverTheIndexAndAReadForEachOtherRow) {
  using Op = bn::test::FakeDisplay::Op;
  Library library;
  const std::vector<std::string> names = library.PutMany(40);
  ASSERT_TRUE(library.desk.Start(library.device.stream, "library"));
  for (const std::string& name : names) {
    ReadAndLeave(library, name);
  }
  const std::size_t refreshes = library.device.display.Count(Op::kRefresh);
  library.device.storage.reads.clear();
  library.screen.Enter(true, 8, false);
  for (int turn = 0; turn < 1000 && library.device.display.Count(Op::kRefresh) == refreshes; ++turn) {
    library.device.display.busy = false;
    library.screen.Tick();
  }
  const std::size_t rows = library.Rows().size();
  EXPECT_EQ(library.Rows().front(), Labels(names, 39, 1).front());
  // The pass takes five reads of eight records, and each row except the open
  // book's takes one.
  EXPECT_EQ(library.device.storage.reads.size(), 5 + rows - 1);
}

TEST(LibraryScreen, ListsABookThatAnotherEpubHasReplacedWithThoseNeverOpened) {
  Library library;
  library.Put("Zuleika.epub");
  ASSERT_TRUE(library.desk.Start(library.device.stream, "library"));
  ReadAndLeave(library, "Zuleika.epub");
  ReadAndLeave(library, "Persuasion.EPUB");
  ReadAndLeave(library, "Emma.epub");
  EXPECT_EQ(library.Rows(), (std::vector<std::string>{"Emma", "Persuasion", "Zuleika"}));
  library.device.storage.Put("/books/Persuasion.EPUB", {1, 2});
  ReadAndLeave(library, "Emma.epub");
  EXPECT_EQ(library.Rows(), (std::vector<std::string>{"Emma", "Zuleika", "Persuasion"}));
  EXPECT_EQ(library.screen.List().Source().MenuTextAt(0, 2).value, "New");
}

TEST(LibraryScreen, ListsTheBooksByNameWhereTheCardFailsToReadTheIndex) {
  Library library;
  library.Put("Zuleika.epub");
  ASSERT_TRUE(library.desk.Start(library.device.stream, "library"));
  ReadAndLeave(library, "Zuleika.epub");
  ReadAndLeave(library, "Persuasion.EPUB");
  library.device.storage.onRead = [&library](const auto& read) {
    library.device.storage.failReads = read.path == bn::reader::LibraryIndex::kPath;
  };
  library.screen.Enter(true, 8, false);
  library.Settle();
  EXPECT_EQ(library.Rows(), (std::vector<std::string>{"Persuasion", "Emma", "Zuleika"})) << "the open book is first";
  EXPECT_EQ(library.device.storage.OpenCount(), 0);
}

TEST(LibraryScreen, ShowsTheTitlesOfBooksNeverOpenedInItsFirstDrawing) {
  using Op = bn::test::FakeDisplay::Op;
  Library library;
  library.device.storage.Put("/books/Emma.epub", bn::test::EpubNamed("Emma, a Novel", "Jane Austen"));
  ASSERT_TRUE(library.desk.Start(library.device.stream, "library"));
  library.screen.Enter(false, 8, true);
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

  // The index now has both books, so another visit opens no EPUB.
  library.screen.Index().ForgetOpen();
  library.device.storage.reads.clear();
  library.screen.Enter(false, 8, true);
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
    library.screen.Enter(false, 8, true);
    library.Settle();
  };
  const auto row = [&library](std::size_t index) { return library.screen.List().Source().MenuTextAt(0, index); };
  visit();
  ASSERT_EQ(row(0).label, "Emma");
  ASSERT_EQ(row(1).label, "Persuasion") << "its file is no EPUB";

  // Until now, the second file was damaged.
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

// A card with `count` books that have titles. Each read takes `readUs`.
struct TitledLibrary : Library {
  explicit TitledLibrary(std::uint64_t readUs, bn::core::DisplaySize panel = kSmallPanel, std::size_t count = 40)
      : Library(panel), names(PutMany(count)) {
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
  library.screen.Enter(false, 8, true);
  auto& display = library.device.display;
  // Run until the library begins to show its first page.
  for (int turn = 0; turn < 1000 && display.Count(Op::kRefresh) == 0; ++turn) {
    library.screen.Tick();
  }
  ASSERT_EQ(display.Count(Op::kRefresh), 1U);
  const std::size_t rows = library.screen.List().ShownPage().count;
  const std::vector<std::string> first = library.Rows();
  EXPECT_EQ(first.front(), library.Titles(0, 1).front()) << "it waited for some";
  EXPECT_EQ(first.back(), Labels(library.names, rows - 1, 1).front()) << "and not for all";

  // The library reads the other titles while the panel refreshes, and draws
  // them together.
  for (int turn = 0; turn < 1000 && library.Rows() != library.Titles(0, rows); ++turn) {
    library.screen.Tick();
  }
  EXPECT_EQ(library.Rows(), library.Titles(0, rows));
  EXPECT_EQ(display.Count(Op::kRefresh), 1U);

  // The second drawing does not wait for the titles of books on other pages, or
  // for kCoverPauseUs.
  const std::uint64_t known = library.device.clock.now;
  for (int turn = 0; turn < 1000 && display.Count(Op::kRefresh) == 1; ++turn) {
    display.busy = false;
    library.screen.Tick();
  }
  EXPECT_LT(library.device.clock.now - known, LibraryScreen::kCoverPauseUs);
  EXPECT_FALSE(library.device.Said("library: read")) << "there are more to read";
  library.Settle();
  EXPECT_TRUE(library.device.Said("library: read 24 titles in"));
  EXPECT_EQ(display.Count(Op::kRefresh), 2U);
}

TEST(LibraryScreen, ReadsTheTitlesOfTheOtherBooksItListedForTheNextPage) {
  using Op = bn::test::FakeDisplay::Op;
  TitledLibrary library(1000);
  library.screen.Enter(false, 8, true);
  library.Settle();
  const std::size_t rows = library.screen.List().ShownPage().count;
  ASSERT_LE(2 * rows, bn::ui::PartSpots::kMostRows);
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

TEST(LibraryScreen, DrawsThePageBeforeReadingAheadAndYieldsBetweenBackgroundBooks) {
  TitledLibrary library(0);
  std::vector<std::string> opened;
  library.device.storage.onRead = [&](const auto& read) {
    if (read.path.starts_with("/books/") && (opened.empty() || opened.back() != read.path)) {
      opened.push_back(read.path);
      library.device.clock.now += LibraryScreen::kBackgroundTurnUs;
    }
  };
  library.screen.Enter(false, 8, true);
  // Stop as soon as the library has drawn the rows, because it can read ahead
  // while the panel refreshes.
  for (int turn = 0; turn < 100 && library.screen.Spots().parts.rows[0].bottom == 0; ++turn) {
    library.Turn();
  }
  const std::size_t rows = library.screen.List().ShownPage().count;
  ASSERT_GT(rows, 0U);
  ASSERT_EQ(opened.size(), rows);
  for (int turn = 0; turn < 100 && opened.size() == rows; ++turn) {
    library.Turn();
  }
  EXPECT_EQ(opened.size(), rows + 1);
  library.Settle();
  EXPECT_EQ(opened.size(), LibraryScreen::kMostListed);
}

TEST(LibraryScreen, SavesAtMostOneTitleInItsOwnTurnEvenOnAFastCard) {
  TitledLibrary library(0);
  const auto& storage = library.device.storage;
  library.screen.Enter(false, 8, true);
  const int start = storage.syncs;
  for (int turn = 0; turn < 1000; ++turn) {
    const int before = storage.syncs;
    const auto reads = storage.reads.size();
    library.Turn();
    if (storage.syncs != before) {
      EXPECT_EQ(storage.syncs - before, 1);
      EXPECT_EQ(storage.reads.size(), reads);
      EXPECT_EQ(storage.OpenCount(), 0);
    }
    if (library.screen.Idle()) {
      break;
    }
  }
  EXPECT_TRUE(library.screen.Idle());
  EXPECT_EQ(storage.syncs - start, static_cast<int>(LibraryScreen::kMostListed));
  EXPECT_EQ(library.Rows(), library.Titles(0, library.Rows().size()));
}

TEST(LibraryScreen, LetsAnIncomingPressOrSleepPrecedeEvenAFastTitleSave) {
  bn::test::FakeInput input;
  Library library;
  auto& storage = library.device.storage;
  storage.Put("/books/Emma.epub", std::vector<std::uint8_t>(512));
  ASSERT_TRUE(library.desk.Start(library.device.stream, "library"));
  library.screen.WatchInput(input);
  library.screen.Enter(false, 8, true);
  storage.onRead = [&](const auto& call) {
    if (call.path == "/books/Emma.epub") {
      input.Press(Button::kPower, library.device.clock.now);
    }
  };
  const int writes = storage.writes;
  for (int turn = 0; turn < 100 && !input.Pending(); ++turn) {
    library.Turn();
  }
  ASSERT_TRUE(input.Pending());
  EXPECT_EQ(storage.writes, writes);
  library.Turn();
  EXPECT_EQ(storage.writes, writes);
  bn::core::InputEvent event{};
  ASSERT_TRUE(input.Next(event));
  library.screen.Sleep();
  library.Settle();
  EXPECT_EQ(storage.writes, writes);
  EXPECT_EQ(storage.OpenCount(), 0);
}

TEST(LibraryScreen, CanSleepBetweenASlowLastReadAndSavingTheTitle) {
  for (const bool sleep : {false, true}) {
    Library library;
    auto& storage = library.device.storage;
    // TitleReader rejects a damaged EPUB after its first read. The library then
    // normally saves an empty title, so that it does not try again.
    storage.Put("/books/Emma.epub", std::vector<std::uint8_t>(512));
    ASSERT_TRUE(library.desk.Start(library.device.stream, "library"));
    library.screen.Enter(false, 8, true);
    bool read = false;
    storage.onRead = [&](const auto& call) {
      if (call.path == "/books/Emma.epub") {
        read = true;
        library.device.clock.now += LibraryScreen::kTitleTurnUs;
      }
    };
    const int writes = storage.writes;
    for (int turn = 0; turn < 100 && !read; ++turn) {
      library.Turn();
    }
    ASSERT_TRUE(read);
    EXPECT_EQ(storage.writes, writes);
    if (sleep) {
      library.screen.Sleep();
    }
    library.Settle();
    EXPECT_EQ(storage.writes == writes, sleep);
    EXPECT_EQ(storage.OpenCount(), 0);
  }
}

TEST(LibraryScreen, HasAPagesTitlesInItsFirstDrawingWhateverTapsComeBeforeIt) {
  using Op = bn::test::FakeDisplay::Op;
  TitledLibrary library(1000);
  const auto tap = [&library] {
    library.Finger(InputEventKind::kTouch, 500, 500);
    library.Finger(InputEventKind::kTouchLift, 500, 500);
  };
  const auto& display = library.device.display;
  // While a press waits, the library draws a page at once, with the names of the
  // files in place of the titles. An early tap must not have that effect.
  const auto draws = [&library, &display, &tap](std::size_t refreshes) {
    for (int turn = 0; turn < 1000 && display.Count(Op::kRefresh) < refreshes; ++turn) {
      tap();
      library.device.display.busy = false;
      library.screen.Tick();
    }
    const bn::ui::Menu::Page page = library.screen.List().ShownPage();
    EXPECT_EQ(library.Rows(), library.Titles(page.first, page.count));
    library.Settle();
    EXPECT_EQ(display.Count(Op::kRefresh), refreshes);
    EXPECT_FALSE(library.screen.Done());
  };
  library.screen.Enter(false, 8, false);
  draws(1);
  // Go to the last page, whose titles the library has not read yet.
  library.Press(Button::kLeft);
  draws(2);
  EXPECT_GT(library.screen.List().ShownPage().first, bn::ui::PartSpots::kMostRows);
}

TEST(LibraryScreen, TakesAPressAndSleepBeforeItReadsMoreTitles) {
  using Op = bn::test::FakeDisplay::Op;
  for (const bool sleeps : {false, true}) {
    TitledLibrary library(70'000);
    library.screen.Enter(false, 8, true);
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

// A card with 40 books that have titles, and an open book. If `cover` is true,
// the open book has a cover of `width` by `height` pixels. Each read of an EPUB
// takes `readUs`.
struct CoverLibrary : TitledLibrary {
  explicit CoverLibrary(std::uint64_t readUs, bool cover = true, std::uint32_t width = 200, std::uint32_t height = 300,
                        bn::core::DisplaySize panel = kSmallPanel)
      : TitledLibrary(0, panel) {
    const std::vector<bn::test::PictureFile> files = {
        {.name = "OEBPS/cover.png", .bytes = bn::test::viewer::LevelsPng(width, height), .cover = cover}};
    const std::vector<bn::test::BookChapter> chapters = {
        {.imported = true, .blocks = {bn::test::BookParagraph("text")}}};
    EXPECT_TRUE(bn::test::PutPictureBook(device.storage, kOpen, "/open.bundle", files, chapters));
    EXPECT_EQ(file.Open(device.storage, "/open.bundle", bn::core::OpenMode::kRead), bn::core::StorageStatus::kOk);
    EXPECT_EQ(bundle.Open(file), bn::epub::BundleStatus::kOk);
    pictures.Book(bundle, kOpen);
    static_cast<void>(shelf.BeginOpen("Zuleika.epub"));
    device.storage.onRead = [this, readUs](const auto& read) {
      if (read.path.starts_with("/books/")) {
        device.clock.now += readUs;
        if (opened.empty() || opened.back() != read.path) {
          opened.push_back(read.path);
        }
      }
    };
  }
  // Enters the library from the open book, as the screen switcher does.
  void Visit() { Visit(pictures); }
  void Visit(bn::reader::PagePictures& with) {
    opened.clear();
    screen.Index().SetOpen({.name = "Zuleika.epub",
                            .epub = {.bytes = bundle.Book().epubBytes},
                            .row = {.known = true, .title = "Zuleika Dobson", .author = "Max Beerbohm"}});
    screen.Covers().Use(with, bytes);
    screen.Covers().UseOpen(bundle, kOpen);
    screen.Enter(true, 8, true);
  }
  // Gives the first `count` of the other books a cover, a bundle, and a record
  // that the reader has opened them.
  void OpenedBefore(std::size_t count) {
    const std::vector<bn::test::PictureFile> files = {
        {.name = "OEBPS/cover.png", .bytes = bn::test::viewer::LevelsPng(200, 300), .cover = true}};
    const std::vector<bn::test::BookChapter> chapters = {
        {.imported = true, .blocks = {bn::test::BookParagraph("text")}}};
    for (std::size_t at = 0; at < count; ++at) {
      const std::string path = bn::reader::BookPath(names[at]);
      ASSERT_TRUE(bn::test::PutPictureBook(device.storage, path, bn::reader::BundlePathOf(path), files, chapters));
      const auto& entry = device.storage.entries.at(path);
      screen.Index().SetOpen(
          {.name = names[at],
           .epub = {.bytes = static_cast<std::uint32_t>(entry.data.size()), .modified = entry.modified},
           .row = {.known = true, .title = "The " + names[at], .author = "Its Author"}});
      screen.Enter(false, 8, true);
      ASSERT_NO_FATAL_FAILURE(Settle());
      screen.Index().ForgetOpen();
    }
    ASSERT_FALSE(screen.Index().SaveDue());
  }
  // Runs turns until the library has begun `count` refreshes. Each refresh ends
  // before the next turn.
  void UntilRefreshes(std::size_t count) {
    for (int turn = 0; turn < 10'000 && device.display.Count(bn::test::FakeDisplay::Op::kRefresh) < count; ++turn) {
      Turn();
    }
    EXPECT_EQ(device.display.Count(bn::test::FakeDisplay::Op::kRefresh), count);
  }
  std::size_t Refreshes() const { return device.display.Count(bn::test::FakeDisplay::Op::kRefresh); }
  // Runs turns until no work is waiting, so that the application would pause.
  // Each refresh ends before the next turn.
  void UntilRest() {
    for (int turn = 0; turn < 10'000; ++turn) {
      device.display.busy = false;
      screen.Tick();
      if (!device.display.busy && !screen.WorkWaiting()) {
        return;
      }
    }
    FAIL() << "never at rest";
  }
  // Returns the size of the open book's cover, or an empty size if it is not
  // ready.
  RowPictureSize Size() const { return screen.Covers().Picture(0).value_or(RowPicture{}).size; }
  // Returns the picture of a row in the last drawing. `row` counts from the
  // start of the list.
  std::optional<RowPicture> Shown(std::size_t row = 0) const {
    return screen.List().Source().MenuTextAt(0, row).picture;
  }
  // These return how many rows had a cover, or an empty frame, in the last
  // drawing.
  std::size_t CoversShown() const {
    return CountShown([](const RowPicture& picture) { return !picture.size.Empty(); });
  }
  std::size_t FramesShown() const {
    return CountShown([](const RowPicture& picture) { return picture.size.Empty() && !picture.blank; });
  }
  template <typename Kind>
  std::size_t CountShown(const Kind& kind) const {
    const bn::ui::Menu::Page page = screen.List().ShownPage();
    std::size_t count = 0;
    for (std::size_t row = page.first; row < page.first + page.count; ++row) {
      const std::optional<RowPicture> picture = Shown(row);
      count += picture && kind(*picture) ? 1U : 0U;
    }
    return count;
  }

  static constexpr const char* kOpen = "/books/Zuleika.epub";
  std::array<std::uint8_t, 4096> buffer{};
  bn::core::BlockFile file{buffer};
  alignas(4) std::array<std::uint8_t, bn::epub::kBundlePageBytes> bundlePage{};
  bn::epub::Bundle bundle{bundlePage};
  bn::reader::PagePictures pictures{device.storage, device.clock, "/cache", 4, 240};
  std::array<std::uint8_t, bn::reader::PageMemory::kBitmapBytes> bytes{};
  std::vector<std::string> opened;  // The EPUBs read, one after another.
};

// A CoverLibrary with an X4's panel. The reader has opened the first `count` of
// the other books.
struct CoversLibrary : CoverLibrary {
  explicit CoversLibrary(std::size_t count) : CoverLibrary(0, true, 200, 300, kTallPanel) { OpenedBefore(count); }
};

// A CoverLibrary with an X4's panel. The first `count` of the other books have
// a cover, and the reader has never opened them.
struct NewCoversLibrary : CoverLibrary {
  explicit NewCoversLibrary(std::size_t count) : CoverLibrary(0, true, 200, 300, kTallPanel) {
    const std::vector<bn::test::PictureFile> files = {
        {.name = "OEBPS/cover.png", .bytes = bn::test::viewer::LevelsPng(200, 300), .cover = true}};
    for (std::size_t at = 0; at < count; ++at) {
      device.storage.Put("/books/" + names[at], bn::test::PackagedEpub("The " + names[at], "Its Author", files));
    }
  }
  void VisitWithoutABook() {
    screen.Covers().Use(pictures, bytes);
    screen.Enter(false, 8, true);
  }
};

constexpr std::optional<RowPicture> kFrame = RowPicture{};

TEST(LibraryScreen, ShowsTheCoversOfBooksNeverOpenedOnEachPage) {
  using Op = bn::test::FakeDisplay::Op;
  constexpr std::size_t kCovers = 22;  // Enough for two pages and part of the third.
  NewCoversLibrary library(kCovers);
  for (int visit = 0; visit < 2; ++visit) {
    SCOPED_TRACE(visit);
    std::size_t before = library.device.display.Count(Op::kRefresh);
    library.VisitWithoutABook();
    for (int page = 0; page < 3; ++page) {
      SCOPED_TRACE(page);
      if (page != 0) {
        before = library.device.display.Count(Op::kRefresh);
        library.Press(Button::kRight);
      }
      library.UntilRefreshes(before + 1);
      const bn::ui::Menu::Page shown = library.screen.List().ShownPage();
      ASSERT_LT(shown.first, kCovers);
      const std::size_t covers = std::min(shown.count, kCovers - shown.first);
      EXPECT_EQ(library.Rows(), library.Titles(shown.first, shown.count));
      EXPECT_EQ(library.FramesShown(), covers);
      EXPECT_EQ(library.CoversShown(), 0U);
      library.Settle();
      EXPECT_EQ(library.CoversShown(), covers) << library.device.AllLines();
      EXPECT_EQ(library.device.display.Count(Op::kRefresh), before + 2);
      for (std::size_t row = 0; row < shown.count; ++row) {
        EXPECT_EQ(library.screen.List().Source().MenuTextAt(0, shown.first + row).value, "New");
      }
    }
    EXPECT_EQ(library.device.Said("library: made 0 covers"), visit == 1);
  }
  EXPECT_FALSE(library.device.storage.Has(bn::reader::BundlePathOf("/books/" + library.names[0])))
      << "it makes no bundle";
}

TEST(LibraryScreen, ShowsTheTitlesOfNewBooksBeforeItMakesTheirCovers) {
  using Op = bn::test::FakeDisplay::Op;
  NewCoversLibrary library(3);
  library.device.storage.onRead = [&library](const auto& read) {
    library.device.clock.now += read.path.starts_with("/books/") ? 70'000 : 0;
  };
  const std::size_t before = library.device.display.Count(Op::kRefresh);
  library.VisitWithoutABook();
  library.UntilRefreshes(before + 1);
  const std::size_t rows = library.screen.List().ShownPage().count;
  EXPECT_NE(library.Rows(), library.Titles(0, rows)) << "the page does not wait for every title";
  library.UntilRefreshes(before + 2);
  EXPECT_EQ(library.Rows(), library.Titles(0, rows)) << "nor do the titles wait for a cover";
  EXPECT_EQ(library.FramesShown(), 3U);
  EXPECT_EQ(library.CoversShown(), 0U);
  EXPECT_FALSE(library.device.Said("library: made"));
  library.Settle();
  EXPECT_EQ(library.CoversShown(), 3U);
  EXPECT_EQ(library.Shown(3), (RowPicture{.blank = true}));
  EXPECT_TRUE(library.device.Said("library: made 3 covers and found 0 in "));
}

TEST(LibraryScreen, ProfilesTheShelfIndexSaveTitlesAndCoversOnlyAtLevelThree) {
  CoverLibrary library(0);
  bn::test::TraceFixture<1024> trace;
  library.Visit();
  library.Settle();
  std::array<bn::core::TraceRecord, 1024> records{};
  const auto events = std::span{records}.first(trace.tracer.Drain(records));
  for (const auto id :
       {bn::reader::kSpanShelfList, bn::reader::kSpanLibraryIndex, bn::reader::kSpanLibrarySave,
        bn::reader::kSpanLibraryTitles, bn::reader::kSpanLibraryTitleSave, bn::reader::kSpanLibraryCovers}) {
    EXPECT_EQ(std::ranges::count(events, id, &bn::core::TraceRecord::id) > 0, BN_TRACE_LEVEL >= 3);
  }
}

TEST(LibraryScreen, YieldsWhileTheCoverWorkerIsBusyAndCanCancelOrCollectIt) {
  for (const bool sleep : {false, true}) {
    bn::test::ControlledJobs jobs;
    jobs.held = true;
    jobs.wakes = true;
    CoverLibrary library(0, true, 200, 300, kTallPanel);
    library.pictures.UseJobs(jobs);
    library.Visit();
    auto& covers = library.screen.Covers();
    for (int turn = 0; turn < 100 && !covers.Searching(); ++turn) {
      library.Turn();
    }
    ASSERT_TRUE(covers.Searching());
    // DitherJobs rejects a small picture, so make the open book's cover large
    // enough.
    covers.Begin({.books = library.shelf.Listed(),
                  .rows = library.screen.Index().Rows(),
                  .openFirst = true,
                  .openRoom = {.width = 100, .height = 150}});
    library.UntilRest();
    ASSERT_TRUE(covers.JobWillWake());
    EXPECT_FALSE(library.screen.Idle());
    EXPECT_FALSE(library.screen.WorkWaiting());
    const auto reads = library.device.storage.reads.size();
    jobs.polls = 0;
    library.Turn();
    EXPECT_EQ(jobs.polls, 1U);
    EXPECT_EQ(library.device.storage.reads.size(), reads);
    jobs.wakes = false;
    EXPECT_TRUE(library.screen.WorkWaiting());
    if (sleep) {
      library.screen.Sleep();
    } else {
      jobs.held = false;
    }
    library.Settle();
    EXPECT_EQ(library.screen.Resting(), sleep);
    EXPECT_EQ(jobs.pending, nullptr);
    EXPECT_EQ(jobs.canceled, sleep ? 1U : 0U);
    EXPECT_EQ(library.Size().Empty(), sleep);
  }
}

TEST(LibraryScreen, ShowsAFrameUntilTheOpenBooksCoverIsMadeAndDrawsThePageOnceMore) {
  using Op = bn::test::FakeDisplay::Op;
  CoverLibrary library(30'000);
  auto& display = library.device.display;
  library.Visit();
  library.UntilRefreshes(1);
  EXPECT_EQ(library.Shown(), kFrame);
  const auto row = library.screen.Spots().parts.rows[0];
  EXPECT_FALSE(library.device.Said("library: made 1 cover"));
  const auto black = [&display] {
    std::size_t pixels = 0;
    for (const std::uint8_t byte : display.shown) {
      pixels += static_cast<std::size_t>(8 - std::popcount(byte));
    }
    return pixels;
  };
  const std::size_t withoutCover = black();
  library.UntilRefreshes(2);
  const RowPictureSize size = library.Size();
  ASSERT_FALSE(size.Empty());
  EXPECT_GT(black(), withoutCover + (std::size_t{size.width} * size.height / 8))
      << "the panel shows the cover's pixels";
  EXPECT_EQ(library.Shown(), (RowPicture{.at = 0, .size = size}));
  EXPECT_EQ(library.screen.Spots().parts.rows[0].bottom, row.bottom) << "the row stays as it was";
  library.Settle();
  EXPECT_TRUE(library.device.Said("library: made 1 cover and found 0 in "));
  EXPECT_EQ(display.Count(Op::kRefresh), 2U);
  EXPECT_FALSE(library.screen.Index().SaveDue());

  // At the next visit, the cover is in the cache, but the first drawing still
  // has an empty frame.
  library.Visit();
  library.UntilRefreshes(3);
  EXPECT_EQ(library.Shown(), kFrame);
  library.Settle();
  EXPECT_EQ(display.Count(Op::kRefresh), 4U);
  EXPECT_EQ(library.Shown(), (RowPicture{.at = 0, .size = size}));
  EXPECT_TRUE(library.device.Said("library: made 0 covers and found 1 in "));
  EXPECT_TRUE(library.opened.empty()) << library.opened.front();
}

TEST(LibraryScreen, MakesTheCoverAfterThePagesTitlesAndBeforeThoseOfTheOtherBooks) {
  CoverLibrary library(100);
  library.Visit();
  library.Settle();
  const std::size_t rows = library.screen.List().ShownPage().count;
  ASSERT_GT(rows, 1U);
  ASSERT_GT(library.opened.size(), rows);
  std::vector<std::string> expected;
  for (std::size_t at = 0; at + 1 < rows; ++at) {
    expected.push_back("/books/" + library.names[at]);
  }
  expected.emplace_back(CoverLibrary::kOpen);
  expected.push_back("/books/" + library.names[rows - 1]);
  library.opened.resize(rows + 1);
  EXPECT_EQ(library.opened, expected);
}

TEST(LibraryScreen, DrawsThePageBeforeItReadsACoverThatTheCardHas) {
  CoverLibrary library(0);
  library.Visit();
  library.Settle();
  bool readTheCover = false;
  library.device.storage.onRead = [&readTheCover](const auto& read) {
    readTheCover = readTheCover || read.path.starts_with("/cache/");
  };
  library.Visit();
  library.UntilRefreshes(library.device.display.Count(bn::test::FakeDisplay::Op::kRefresh) + 1);
  EXPECT_EQ(library.Shown(), kFrame);
  EXPECT_FALSE(readTheCover);
  library.Settle();
  EXPECT_TRUE(readTheCover);
  EXPECT_FALSE(library.Size().Empty());
  EXPECT_EQ(library.Shown(), (RowPicture{.at = 0, .size = library.Size()}));
}

TEST(LibraryScreen, DrawsTheFrameBeforeTheCoverWhereverThePanelShowedSomethingElse) {
  CoverLibrary library(0);
  const auto refreshes = [&library] { return library.device.display.Count(bn::test::FakeDisplay::Op::kRefresh); };
  library.Visit();
  library.Settle();
  const RowPicture cover{.at = 0, .size = library.Size()};
  ASSERT_FALSE(cover.size.Empty());
  ASSERT_EQ(library.Shown(), cover);

  // The panel showed the rows of another page.
  library.Press(Button::kRight);
  library.Settle();
  std::size_t before = refreshes();
  library.Press(Button::kLeft);
  library.UntilRefreshes(before + 1);
  EXPECT_EQ(library.Shown(), kFrame);
  library.Settle();
  EXPECT_EQ(library.Shown(), cover);
  EXPECT_EQ(refreshes(), before + 2);

  // If a press moves the mark before the second drawing, the library draws the
  // cover together with the moved mark.
  library.Press(Button::kRight);
  library.Settle();
  before = refreshes();
  library.Press(Button::kLeft);
  library.UntilRefreshes(before + 1);
  ASSERT_EQ(library.Shown(), kFrame);
  library.Press(Button::kDown);
  library.UntilRefreshes(before + 2);
  EXPECT_EQ(library.Shown(), cover);
  library.Settle();
  EXPECT_EQ(refreshes(), before + 2);

  // If the mark moves on a page that shows the cover, the cover stays.
  library.Press(Button::kUp);
  library.UntilRefreshes(before + 3);
  EXPECT_EQ(library.Shown(), cover);
  library.Settle();
  EXPECT_EQ(refreshes(), before + 3);

  // The panel has failed and started again.
  library.device.display.failWrites = true;
  library.Press(Button::kDown);
  for (int turn = 0; turn < 1000 && !library.device.Said("library: the panel failed"); ++turn) {
    library.device.display.busy = false;
    library.screen.Tick();
  }
  ASSERT_TRUE(library.device.Said("library: the panel failed"));
  library.device.display.failWrites = false;
  before = refreshes();
  library.Press(Button::kDown);
  library.UntilRefreshes(before + 1);
  EXPECT_EQ(library.Shown(), kFrame);
  library.Settle();
  EXPECT_EQ(library.Shown(), cover);
}

TEST(LibraryScreen, DrawsThePageBeforeItMakesACoverThatTheCacheHasLost) {
  using Op = bn::test::FakeDisplay::Op;
  for (const bool newTitle : {false, true}) {
    SCOPED_TRACE(newTitle);
    CoverLibrary library(30'000);
    library.Visit();
    library.Settle();
    const RowPictureSize size = library.Size();
    ASSERT_FALSE(size.Empty());
    // The cache is lost, and the device has restarted.
    std::erase_if(library.device.storage.entries, [](const auto& entry) { return entry.first.starts_with("/cache/"); });
    bn::reader::PagePictures fresh(library.device.storage, library.device.clock, "/cache", 4, 240);
    fresh.Book(library.bundle, CoverLibrary::kOpen);
    if (newTitle) {
      library.device.storage.Put("/books/Emma.epub", bn::test::EpubNamed("Another Emma", "Its Author"));
    }
    library.Visit(fresh);
    library.UntilRefreshes(library.device.display.Count(Op::kRefresh) + 1);
    EXPECT_EQ(library.Shown(), kFrame);
    EXPECT_TRUE(std::ranges::find(library.opened, CoverLibrary::kOpen) == library.opened.end());
    library.Settle();
    EXPECT_EQ(library.opened.front(), newTitle ? "/books/Emma.epub" : CoverLibrary::kOpen);
    EXPECT_EQ(library.Rows()[1], newTitle ? "Another Emma" : "The Emma.epub");
    EXPECT_TRUE(library.device.Said("library: made 1 cover"));
    EXPECT_EQ(library.Shown(), (RowPicture{.at = 0, .size = size}));
  }
}

TEST(LibraryScreen, DrawsTheFramesFirstWhereTheCoversAreReadyBeforeThePanelIs) {
  CoversLibrary library(2);
  library.Visit();
  library.Settle();
  std::size_t before = library.device.display.Count(bn::test::FakeDisplay::Op::kRefresh);
  // The library enters while the panel still refreshes to show a menu.
  library.desk.drawer.DrawBand("The menu", library.desk.panel, 8);
  library.desk.panel.Show(bn::ui::GlyphPanel::Change::kTurn);
  ++before;
  for (int turn = 0; turn < 1000 && library.device.display.Count(bn::test::FakeDisplay::Op::kRefresh) < before;
       ++turn) {
    static_cast<void>(library.desk.panel.Tick(library.device.clock.now + 20'000, false));
  }
  ASSERT_TRUE(library.device.display.busy);
  library.Visit();
  for (int turn = 0; turn < 1000 && (library.Size().Empty() || library.screen.Covers().Working()); ++turn) {
    library.screen.Tick();
  }
  ASSERT_FALSE(library.Size().Empty() || library.screen.Covers().Working());
  ASSERT_EQ(library.device.display.Count(bn::test::FakeDisplay::Op::kRefresh), before);
  library.UntilRefreshes(before + 1);
  EXPECT_EQ(library.Shown(), kFrame);
  EXPECT_EQ(library.FramesShown(), 3U);
  library.Settle();
  EXPECT_EQ(library.Shown(), (RowPicture{.at = 0, .size = library.Size()}));
  EXPECT_EQ(library.CoversShown(), 3U);
  EXPECT_EQ(library.device.display.Count(bn::test::FakeDisplay::Op::kRefresh), before + 2);
}

TEST(LibraryScreen, MakesTheCoverAfterThePanelFailedAndStartedAgain) {
  CoverLibrary library(30'000);
  library.Visit();
  library.UntilRefreshes(1);
  ASSERT_EQ(library.Shown(), kFrame);
  // The panel fails at the drawing for a press.
  library.device.display.failWrites = true;
  library.Press(Button::kDown);
  for (int turn = 0; turn < 1000 && !library.device.Said("library: the panel failed"); ++turn) {
    library.device.display.busy = false;
    library.screen.Tick();
  }
  ASSERT_TRUE(library.device.Said("library: the panel failed"));
  ASSERT_FALSE(library.device.Said("library: made 1 cover"));
  EXPECT_FALSE(library.screen.Covers().Working());
  library.device.display.failWrites = false;
  library.Press(Button::kDown);
  library.Settle();
  EXPECT_TRUE(library.device.Said("library: made 1 cover"));
  EXPECT_EQ(library.Shown(), (RowPicture{.at = 0, .size = library.Size()}));
}

TEST(LibraryScreen, GivesUpACoverForAPressOrSleepAndMakesItWhenItNextShowsTheRow) {
  enum class Then : std::uint8_t { kNextPage, kMark, kChoose, kSleep };
  for (const Then then : {Then::kNextPage, Then::kMark, Then::kChoose, Then::kSleep}) {
    SCOPED_TRACE(int{std::to_underlying(then)});
    CoverLibrary library(30'000);
    library.Visit();
    library.UntilRefreshes(1);
    for (int turn = 0; turn < 1000 && (library.opened.empty() || library.opened.back() != CoverLibrary::kOpen);
         ++turn) {
      library.device.display.busy = false;
      library.screen.Tick();
    }
    ASSERT_TRUE(library.screen.Covers().Working() && !library.screen.Covers().Searching());
    if (then == Then::kSleep) {
      library.screen.Sleep();
    } else {
      library.Press(then == Then::kNextPage ? Button::kRight : then == Then::kMark ? Button::kDown : Button::kConfirm);
    }
    library.Settle();
    EXPECT_FALSE(library.screen.Covers().Working());
    EXPECT_FALSE(library.pictures.Any());
    EXPECT_EQ(library.device.storage.OpenCount(), 1) << "the bundle alone";
    // Moving the mark does not change the page, so the library still makes the
    // cover.
    EXPECT_EQ(library.device.Said("library: made 1 cover"), then == Then::kMark);
    EXPECT_EQ(library.screen.Resting(), then == Then::kSleep);
    EXPECT_EQ(library.screen.Done(), then == Then::kChoose);
    if (then == Then::kNextPage) {
      library.Press(Button::kLeft);
      library.Settle();
      EXPECT_TRUE(library.device.Said("library: made 1 cover"));
      const RowPictureSize size = library.Size();
      EXPECT_EQ(library.Shown(), (RowPicture{.at = 0, .size = size}));
      // At later visits to the page, the cover is in the cache.
      library.opened.clear();
      library.device.storage.reads.clear();
      library.Press(Button::kRight);
      library.Settle();
      library.Press(Button::kLeft);
      library.Settle();
      EXPECT_EQ(library.Shown(), (RowPicture{.at = 0, .size = size}));
      EXPECT_TRUE(library.device.Said("library: made 0 covers and found 1 in "));
      EXPECT_TRUE(std::ranges::find(library.opened, CoverLibrary::kOpen) == library.opened.end());
    }
  }
}

TEST(LibraryScreen, ShowsTheCoversOfThePagesOpenedBooksTogether) {
  using Op = bn::test::FakeDisplay::Op;
  for (const bool open : {false, true}) {
    SCOPED_TRACE(open);
    CoversLibrary library(2);
    const auto visit = [&library, open] {
      if (open) {
        library.Visit();
      } else {
        library.screen.Covers().Use(library.pictures, library.bytes);
        library.screen.Enter(false, 8, true);
      }
    };
    // The library makes the covers at the first visit, and finds them in the
    // cache at the second.
    const std::size_t covers = open ? 3 : 2;
    for (int time = 0; time < 2; ++time) {
      SCOPED_TRACE(time);
      const std::size_t before = library.device.display.Count(Op::kRefresh);
      visit();
      library.UntilRefreshes(before + 1);
      EXPECT_EQ(library.FramesShown(), covers);
      EXPECT_EQ(library.CoversShown(), 0U);
      const std::vector<std::string> rows = library.Rows();
      library.Settle();
      EXPECT_EQ(library.CoversShown(), covers) << library.device.AllLines();
      EXPECT_EQ(library.FramesShown(), 0U);
      EXPECT_EQ(library.Rows(), rows);
      EXPECT_EQ(library.device.display.Count(Op::kRefresh), before + 2) << "one refresh brings them all";
      // The book in the last row is new, so the row has only a blank space.
      EXPECT_EQ(library.Shown(library.screen.List().ShownPage().count - 1), (RowPicture{.blank = true}));
    }
    EXPECT_EQ(library.device.storage.OpenCount(), 1) << "the open book's bundle";
  }
}

TEST(LibraryScreen, ShowsEachPagesCoversInItsOwnRowsAfterTheirFrames) {
  using Op = bn::test::FakeDisplay::Op;
  constexpr std::size_t kOpened = 18;
  CoversLibrary library(kOpened);
  library.Visit();
  library.Settle();
  // Turn forward to the third page, where the reader has opened only some of
  // the books, and then back.
  for (const Button button : {Button::kRight, Button::kRight, Button::kLeft, Button::kLeft}) {
    const std::size_t before = library.device.display.Count(Op::kRefresh);
    library.Press(button);
    library.UntilRefreshes(before + 1);
    const bn::ui::Menu::Page page = library.screen.List().ShownPage();
    ASSERT_LE(page.first, kOpened);
    const std::size_t covers = std::min(page.count, kOpened + 1 - page.first);
    EXPECT_EQ(library.FramesShown(), covers);
    EXPECT_EQ(library.CoversShown(), 0U);
    library.Settle();
    EXPECT_EQ(library.CoversShown(), covers);
    for (std::size_t row = 0; row < page.count; ++row) {
      EXPECT_EQ(library.Shown(page.first + row), library.screen.Covers().Picture(row)) << row;
    }
    EXPECT_EQ(library.device.display.Count(Op::kRefresh), before + 2);
  }
  EXPECT_EQ(library.screen.List().ShownPage().first, 0U);
}

TEST(LibraryScreen, ShowsTheCoversThatAreReadyWhileOthersTakeLong) {
  // The least time to make a cover. Both values are longer than kCoverPauseUs.
  for (const std::uint64_t each : {2'000'000U, 1'000'000U}) {
    SCOPED_TRACE(each);
    CoversLibrary library(6);
    std::string last;
    std::uint64_t longest = 0;
    library.device.storage.onRead = [&library, &last, each](const auto& read) {
      if (read.path.starts_with("/books/") && read.path != last) {
        last = read.path;
        library.device.clock.now += each;
      }
    };
    library.device.storage.reads.clear();
    const std::size_t before = library.Refreshes();
    library.Visit();
    std::vector<std::size_t> shown;
    std::uint64_t drawn = 0;
    for (int turn = 0; turn < 50'000 && !library.screen.Idle(); ++turn) {
      library.Turn();
      if (library.Refreshes() != before + shown.size()) {
        shown.push_back(library.CoversShown());
        const std::uint64_t now = library.device.clock.now;
        longest = std::max(longest, shown.size() == 1 ? 0 : now - drawn);
        drawn = now;
      }
    }
    const std::size_t covers = library.CoversShown();
    ASSERT_EQ(covers, 7U) << library.device.AllLines();
    // The first drawing has only frames. Each later drawing adds all the covers
    // made in about kCoverShowUs, not one cover at a time.
    ASSERT_GE(shown.size(), 3U);
    EXPECT_LE(shown.size(), 2 + ((covers * each) / LibraryScreen::kCoverShowUs));
    EXPECT_EQ(shown.front(), 0U);
    EXPECT_TRUE(std::ranges::adjacent_find(shown, std::greater_equal<>()) == shown.end()) << "each brings more";
    EXPECT_LE(longest, LibraryScreen::kCoverShowUs + each + 100'000);
  }
}

// Longer than the few turns that the library needs to handle a press. The test
// clock advances a little at each reading.
constexpr std::uint64_t kFewTurnsUs = 50'000;

TEST(LibraryScreen, DrawsTheCoversOnlyOnceThePageHasBeenShownForAWhile) {
  CoversLibrary library(2);
  library.Visit();
  library.Settle();
  const std::size_t before = library.Refreshes();
  library.Visit();
  library.UntilRest();
  // The covers are ready, and so are the titles of the next page.
  EXPECT_EQ(library.Refreshes(), before + 1);
  EXPECT_EQ(library.FramesShown(), 3U);
  EXPECT_FALSE(library.Size().Empty());
  EXPECT_FALSE(library.screen.Covers().Working());
  EXPECT_FALSE(library.screen.Idle()) << "the device may not sleep yet";
  library.device.clock.now += LibraryScreen::kCoverPauseUs - kFewTurnsUs;
  library.screen.Tick();
  EXPECT_FALSE(library.screen.WorkWaiting());
  EXPECT_EQ(library.FramesShown(), 3U);
  library.device.clock.now += kFewTurnsUs;
  EXPECT_TRUE(library.screen.WorkWaiting());
  library.Settle();
  EXPECT_EQ(library.CoversShown(), 3U);
  EXPECT_EQ(library.Refreshes(), before + 2);
}

TEST(LibraryScreen, CountsTheWhileFromTheEndOfThePagesRefresh) {
  CoversLibrary library(2);
  library.Visit();
  library.Settle();
  const std::size_t before = library.Refreshes();
  library.Visit();
  for (int turn = 0; turn < 1000 && library.Refreshes() == before; ++turn) {
    library.screen.Tick();
  }
  // The covers become ready while the panel is busy for longer than the pause.
  for (int turn = 0; turn < 1000; ++turn) {
    library.screen.Tick();
  }
  ASSERT_FALSE(library.Size().Empty() || library.screen.Covers().Working());
  library.device.clock.now += 2 * LibraryScreen::kCoverPauseUs;
  library.UntilRest();
  EXPECT_EQ(library.Refreshes(), before + 1);
  EXPECT_EQ(library.CoversShown(), 0U);
  library.device.clock.now += LibraryScreen::kCoverPauseUs;
  library.Settle();
  EXPECT_EQ(library.CoversShown(), 3U);
}

TEST(LibraryScreen, ActsAtOnceOnAPressOrSleepThatComesBeforeTheCovers) {
  enum class Then : std::uint8_t { kNextPage, kMark, kChoose, kBack, kSleep };
  for (const Then then : {Then::kNextPage, Then::kMark, Then::kChoose, Then::kBack, Then::kSleep}) {
    SCOPED_TRACE(int{std::to_underlying(then)});
    CoversLibrary library(12);
    library.Visit();
    library.Settle();
    const std::size_t before = library.Refreshes();
    library.Visit();
    library.UntilRest();
    ASSERT_FALSE(library.screen.Covers().Working());
    library.device.clock.now += LibraryScreen::kCoverPauseUs - kFewTurnsUs;
    ASSERT_FALSE(library.screen.WorkWaiting());
    if (then == Then::kSleep) {
      library.screen.Sleep();
    } else {
      library.Press(then == Then::kNextPage ? Button::kRight
                    : then == Then::kMark   ? Button::kDown
                    : then == Then::kChoose ? Button::kConfirm
                                            : Button::kBack);
    }
    // kCoverPauseUs ends before the library has acted on the press.
    library.device.clock.now += kFewTurnsUs;
    const std::uint64_t pressed = library.device.clock.now;
    if (then == Then::kChoose || then == Then::kBack) {
      library.Settle();
      EXPECT_TRUE(library.screen.Done());
      EXPECT_EQ(library.screen.Chosen().has_value(), then == Then::kChoose);
      EXPECT_EQ(library.Refreshes(), before + 1) << "nothing to wait for";
      EXPECT_LT(library.device.clock.now, pressed + kFewTurnsUs);
      continue;
    }
    library.UntilRefreshes(before + 2);
    EXPECT_LT(library.device.clock.now, pressed + kFewTurnsUs);
    if (then == Then::kNextPage) {
      EXPECT_NE(library.screen.List().ShownPage().first, 0U);
      EXPECT_EQ(library.CoversShown(), 0U);
    } else if (then == Then::kMark) {
      EXPECT_EQ(library.screen.List().Mark(), 1U);
      EXPECT_NE(library.CoversShown(), 0U) << "the drawing brings them";
      library.Settle();
      EXPECT_EQ(library.Refreshes(), before + 2);
    } else {
      library.Settle();
      EXPECT_TRUE(library.screen.Resting());
      EXPECT_EQ(library.Refreshes(), before + 2) << "the band alone";
    }
  }
}

TEST(LibraryScreen, TurnsQuicklyThroughPagesOfCoversWithARefreshForEach) {
  CoversLibrary library(40);
  library.Visit();
  library.Settle();
  // Press a button each time the panel has shown a page for a little less than
  // kCoverPauseUs.
  const std::size_t before = library.Refreshes();
  const std::size_t rows = library.screen.List().ShownPage().count;
  std::size_t pages = 0;
  for (const Button button : {Button::kRight, Button::kRight, Button::kRight, Button::kLeft, Button::kLeft}) {
    library.Press(button);
    library.UntilRest();
    library.device.clock.now += LibraryScreen::kCoverPauseUs - kFewTurnsUs;
    ++pages;
    EXPECT_EQ(library.Refreshes(), before + pages);
    EXPECT_EQ(library.FramesShown(), library.screen.List().ShownPage().count);
    EXPECT_EQ(library.CoversShown(), 0U);
  }
  EXPECT_EQ(library.screen.List().ShownPage().first, rows);
  library.Settle();
  EXPECT_EQ(library.CoversShown(), library.screen.List().ShownPage().count);
  EXPECT_EQ(library.Refreshes(), before + pages + 1);
}

TEST(LibraryScreen, ShowsCoversWithFastRefreshesThatDoNotHastenAHalfOne) {
  using Op = bn::test::FakeDisplay::Op;
  CoversLibrary library(40);
  library.Visit();
  library.Settle();
  // For each page, the library refreshes the panel twice: for the page, and for
  // its covers.
  std::size_t from = library.device.display.calls.size();
  std::vector<bool> halves;
  for (std::uint32_t page = 0; page < 2 * bn::ui::GlyphPanel::kHalfEvery; ++page) {
    library.Press(page % 2 == 0 ? Button::kRight : Button::kLeft);
    library.Settle();
    std::vector<bn::core::RefreshMode> modes;
    for (; from < library.device.display.calls.size(); ++from) {
      if (library.device.display.calls[from].op == Op::kRefresh) {
        modes.push_back(library.device.display.calls[from].mode);
      }
    }
    ASSERT_EQ(modes.size(), 2U);
    EXPECT_EQ(modes[1], bn::core::RefreshMode::kFast) << page;
    halves.push_back(modes[0] != bn::core::RefreshMode::kFast);
  }
  EXPECT_EQ(std::ranges::count(halves, true), 2);
  const auto first = std::ranges::find(halves, true);
  EXPECT_TRUE(*(first + bn::ui::GlyphPanel::kHalfEvery)) << "every fifteenth page";
}

TEST(LibraryScreen, KeepsTheTextOfEachPageOnOneLineWhetherItsBooksHaveCoversOrNot) {
  CoversLibrary library(1);
  library.Visit();
  library.Settle();
  const std::size_t rows = library.screen.List().ShownPage().count;
  ASSERT_GT(rows, 2U);
  EXPECT_FALSE(library.Shown(1).value_or(RowPicture{}).size.Empty());
  for (std::size_t row = 2; row < rows; ++row) {
    EXPECT_EQ(library.Shown(row), (RowPicture{.blank = true})) << row;
  }
  // No book on the next page has been opened, so its rows have no space for a
  // cover.
  library.Press(Button::kRight);
  library.Settle();
  const bn::ui::Menu::Page page = library.screen.List().ShownPage();
  ASSERT_EQ(page.first, rows);
  for (std::size_t row = page.first; row < page.first + page.count; ++row) {
    EXPECT_EQ(library.Shown(row), std::nullopt) << row;
  }
}

TEST(LibraryScreen, GivesUpTheCoversOfAPageForTheNextAtAnyStep) {
  // Turn the page after each possible number of turns.
  CoversLibrary library(3);
  bool settled = false;
  for (int turns = 0; !settled; ++turns) {
    ASSERT_LT(turns, 2000);
    std::erase_if(library.device.storage.entries, [](const auto& entry) { return entry.first.starts_with("/cache/"); });
    library.device.clock.now += 1'000'000;
    library.Visit();
    for (int turn = 0; turn < turns && !settled; ++turn) {
      library.Turn();
      settled = library.screen.Idle();
    }
    library.Press(Button::kRight);
    ASSERT_NO_FATAL_FAILURE(library.Settle());
    EXPECT_FALSE(library.pictures.Any());
    EXPECT_EQ(library.device.storage.OpenCount(), 1);
    EXPECT_EQ(library.CoversShown(), 0U);
    library.Press(Button::kLeft);
    ASSERT_NO_FATAL_FAILURE(library.Settle());
    EXPECT_EQ(library.CoversShown(), 4U);
    if (::testing::Test::HasFailure()) {
      FAIL() << "after " << turns << " turns";
    }
  }
}

TEST(LibraryScreen, DrawsTheNoteOnceWhereTheNextPageOfCoversCannotBeListed) {
  CoversLibrary library(3);
  library.Visit();
  library.Settle();
  ASSERT_EQ(library.CoversShown(), 4U);
  // The library does not hold the names on the last page, so it must list the
  // folder.
  library.device.storage.failListing = true;
  const std::size_t before = library.device.display.Count(bn::test::FakeDisplay::Op::kRefresh);
  library.Press(Button::kLeft);
  library.Settle();
  EXPECT_EQ(library.screen.List().Source().MenuCount(0), 0U);
  EXPECT_EQ(library.device.display.Count(bn::test::FakeDisplay::Op::kRefresh), before + 1);
}

TEST(LibraryScreen, LeavesNoRoomForTheCoverOfABookWithoutOne) {
  CoverLibrary library(0, /*cover=*/false);
  library.Visit();
  library.Settle();
  EXPECT_FALSE(library.Shown());
  EXPECT_TRUE(library.device.Said("library: made 0 covers and found 0 in "));
  EXPECT_TRUE(library.device.Said("; 1 book has none"));
  EXPECT_TRUE(std::ranges::find(library.opened, CoverLibrary::kOpen) == library.opened.end());
}

TEST(LibraryScreen, KeepsNothingOfABookThatTheCardFailedToRead) {
  TitledLibrary library(1000);
  library.device.storage.onRead = [&library](const auto& read) {
    library.device.storage.failReads = read.path.ends_with(library.names[1]);
  };
  library.screen.Enter(false, 8, true);
  library.Settle();
  EXPECT_TRUE(library.device.Said("library: the card failed as the library read a title"));
  EXPECT_EQ(library.Rows()[0], library.Titles(0, 1).front());
  EXPECT_EQ(library.Rows()[1], Labels(library.names, 1, 1).front());

  // The next visit reads it.
  library.device.storage.onRead = {};
  library.device.storage.failReads = false;
  library.screen.Enter(false, 8, true);
  library.Settle();
  EXPECT_EQ(library.Rows()[1], library.Titles(1, 1).front());
}

TEST(LibraryScreen, SaysThatABookIsFinishedOnlyWhereItsShareIsExact) {
  bn::reader::LibraryList list;
  const std::vector<ListedBook> books = {
      {.name = "a.epub"}, {.name = "b.epub"}, {.name = "c.epub"}, {.name = "d.epub"}};
  list.Set(books.size(), 0, books, false);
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
  EXPECT_EQ(list.MenuTextAt(0, 3).label, "d");  // The name of a file without a title.
}

TEST(LibraryScreen, DoesNotCallABookNewWhereItCouldNotReadTheIndex) {
  bn::reader::LibraryList list;
  const std::vector<ListedBook> books = {{.name = "a.epub"}, {.name = "b.epub"}};
  list.Set(books.size(), 0, books, false);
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
  library.screen.Enter(true, 8, true);
  for (int turn = 0; turn < 1000 && !library.screen.Index().SaveDue(); ++turn) {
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
  library.screen.Enter(true, 8, true);
  library.screen.Sleep();
  library.Settle();
  EXPECT_TRUE(library.screen.Resting());
  EXPECT_TRUE(library.device.storage.Has(std::string(bn::reader::LibraryIndex::kPath)));
}

TEST(LibraryScreen, SleepsWithoutReadingTheRestOfTheOrderWhereNoBookIsOpen) {
  Library library;
  ASSERT_TRUE(library.desk.Start(library.device.stream, "library"));
  for (const std::string& name : library.PutMany(30)) {
    ReadAndLeave(library, name);
  }
  auto& storage = library.device.storage;
  const int listings = storage.directoryOpens;
  library.screen.Index().ForgetOpen();
  library.screen.Enter(false, 8, true);
  storage.reads.clear();
  library.screen.Tick();
  library.screen.Sleep();
  library.Settle();
  EXPECT_TRUE(library.screen.Resting());
  EXPECT_EQ(storage.reads.size(), 1U);
  EXPECT_EQ(storage.directoryOpens, listings);
}

TEST(LibraryScreen, OnlyOffersBackWithAnOpenBook) {
  Library library;
  ASSERT_TRUE(library.desk.Start(library.device.stream, "library"));
  static_cast<void>(library.shelf.BeginOpen("Emma.epub"));
  library.screen.Enter(true, 8, false);
  library.Settle();
  EXPECT_TRUE(library.screen.Spots().back);
  library.Press(Button::kBack);
  library.Settle();
  ASSERT_TRUE(library.screen.Done());
  EXPECT_FALSE(library.screen.Chosen());

  library.screen.Enter(false, 8, false);
  library.Settle();
  EXPECT_FALSE(library.screen.Spots().back);
  library.Press(Button::kBack);
  library.Settle();
  ASSERT_TRUE(library.screen.Idle());
  EXPECT_FALSE(library.screen.Done());
  const auto& parts = library.screen.Spots().parts;
  ASSERT_GE(parts.count, 2U);
  const auto y = (parts.rows[1].top + parts.rows[1].bottom) * 500 / library.desk.panel.PageHeight();
  library.Finger(InputEventKind::kTouch, 20, static_cast<std::uint16_t>(y));
  library.Finger(InputEventKind::kTouchLift, 500, static_cast<std::uint16_t>(y));
  library.Settle();
  ASSERT_FALSE(library.screen.Done());
  library.Finger(InputEventKind::kTouch, 500, static_cast<std::uint16_t>(y));
  library.Settle();
  EXPECT_FALSE(library.screen.Done());
  library.Finger(InputEventKind::kTouchLift, 500, static_cast<std::uint16_t>(y));
  library.Settle();
  EXPECT_TRUE(library.screen.Done());
  EXPECT_EQ(library.screen.Chosen(), "Persuasion.EPUB");
}

TEST(LibraryScreen, LeavesForTheSettingsAtTheirTabWithoutChoosingABook) {
  // With buttons, the reader first moves the mark to the tabs. With touch, a
  // tap on the tab is enough.
  for (const bool touch : {false, true}) {
    Library library;
    library.PutMany(40);
    ASSERT_TRUE(library.desk.Start(library.device.stream, "library"));
    static_cast<void>(library.shelf.BeginOpen("Emma.epub"));
    library.screen.Enter(true, 8, !touch);
    library.Settle();
    if (touch) {
      library.Finger(InputEventKind::kTouch, 500, 5);
      library.Finger(InputEventKind::kTouchLift, 500, 5);
    } else {
      library.Press(Button::kUp);
      library.Settle();
      EXPECT_TRUE(library.device.Said("library: 40 books, the mark on the tabs"));
      library.Press(Button::kConfirm);
      library.Settle();
      ASSERT_FALSE(library.screen.Done()) << "the tab with the mark is the library's own";
      library.Press(Button::kRight);
    }
    library.Settle();
    ASSERT_TRUE(library.screen.Done());
    EXPECT_EQ(library.screen.TabAsked(), LibraryTab::kSettings);
    EXPECT_FALSE(library.screen.Chosen());
    EXPECT_FALSE(library.screen.Empty());
    EXPECT_TRUE(library.shelf.Listed().empty());
    EXPECT_TRUE(library.desk.panel.Glyphs().empty());
    EXPECT_EQ(library.desk.fonts.Held(), 0U);

    // Enter() resets TabAsked().
    library.screen.Enter(true, 8, !touch);
    library.Settle();
    EXPECT_FALSE(library.screen.Done());
    EXPECT_EQ(library.screen.TabAsked(), LibraryTab::kLibrary);
    EXPECT_EQ(library.screen.List().Mark(), 0U);
  }
}

// Opens Settings with a tap on its tab, and then enters the library again at its
// last place.
void VisitTheSettings(Library& library, bool open) {
  library.Finger(InputEventKind::kTouch, 500, 5);
  library.Finger(InputEventKind::kTouchLift, 500, 5);
  library.Settle();
  ASSERT_TRUE(library.screen.Done());
  ASSERT_EQ(library.screen.TabAsked(), LibraryTab::kSettings);
  const LibraryPlace place = library.screen.Place();
  library.screen.Enter(open, 8, true, {}, place);
  library.Settle();
}

TEST(LibraryScreen, ReturnsToItsPageAndMarkInOneListing) {
  // An open book is in the first row, below its own heading.
  for (const bool open : {false, true}) {
    SCOPED_TRACE(open);
    Library library;
    const std::vector<std::string> names = library.PutMany(100);
    ASSERT_TRUE(library.desk.Start(library.device.stream, "library"));
    for (std::size_t read = 0; read < 20; ++read) {
      ReadAndLeave(library, names[(read * 7) % names.size()]);
    }
    if (!open) {
      library.screen.Index().ForgetOpen();
    }
    library.screen.Enter(open, 8, true);
    library.Settle();
    const std::size_t pages = library.screen.List().ShownPage().pages;
    for (std::size_t page = 0; page < pages; ++page) {
      SCOPED_TRACE(page);
      ASSERT_EQ(library.screen.List().ShownPage().number, page);
      if (page % 2 == 1) {
        library.Press(Button::kDown);
        library.Settle();
      }
      const std::vector<std::string> rows = library.Rows();
      const std::size_t mark = library.screen.List().Mark();
      ASSERT_NO_FATAL_FAILURE(VisitTheSettings(library, open));
      EXPECT_EQ(library.screen.Listings(), 1U);
      EXPECT_EQ(library.screen.List().ShownPage().number, page);
      EXPECT_EQ(library.screen.List().Mark(), mark);
      EXPECT_EQ(library.Rows(), rows);
      EXPECT_EQ(library.screen.List().Source().MenuItemAt(0, 0).current, open);
      library.Press(Button::kRight);
      library.Settle();
    }
  }
}

TEST(LibraryScreen, ReturnsToTheNextBookIfTheCardNoLongerHoldsThePagesFirstBook) {
  Library library;
  std::vector<std::string> names = library.PutMany(60);
  ASSERT_TRUE(library.desk.Start(library.device.stream, "library"));
  library.screen.Enter(false, 8, true);
  library.Settle();
  library.Press(Button::kRight);
  library.Settle();
  const std::size_t first = library.screen.List().ShownPage().first;
  ASSERT_GT(first, 0U);
  ASSERT_EQ(library.device.storage.Remove("/books/" + names[first]), bn::core::StorageStatus::kOk);
  names.erase(names.begin() + static_cast<std::ptrdiff_t>(first));
  ASSERT_NO_FATAL_FAILURE(VisitTheSettings(library, false));
  EXPECT_EQ(library.screen.List().Mark(), first);
  EXPECT_EQ(library.Rows(), Labels(names, first, library.screen.List().ShownPage().count));

  // If no book follows either, the library shows its last page.
  for (std::size_t at = first; at < names.size(); ++at) {
    ASSERT_EQ(library.device.storage.Remove("/books/" + names[at]), bn::core::StorageStatus::kOk);
  }
  ASSERT_NO_FATAL_FAILURE(VisitTheSettings(library, false));
  EXPECT_EQ(library.screen.List().Mark(), first - 1);
  EXPECT_EQ(library.screen.List().ShownPage().number, library.screen.List().ShownPage().pages - 1);
}

TEST(LibraryScreen, ReturnsToTheRightPageIfManyNamesBeginWithTheSameBytes) {
  Library library;
  const std::string series(LibraryPlace::kMostNameBytes, 'S');
  std::vector<std::string> names = library.books;
  for (int book = 10; book < 30; ++book) {
    names.push_back(series + " " + std::to_string(book) + ".epub");
    library.Put(names.back());
  }
  ASSERT_TRUE(library.desk.Start(library.device.stream, "library"));
  library.screen.Enter(false, 8, true);
  library.Settle();
  const std::size_t pages = library.screen.List().ShownPage().pages;
  ASSERT_GT(pages, 2U);
  for (std::size_t page = 1; page < pages; ++page) {
    library.Press(Button::kRight);
    library.Settle();
    const std::size_t mark = library.screen.List().Mark();
    ASSERT_NO_FATAL_FAILURE(VisitTheSettings(library, false));
    EXPECT_EQ(library.screen.List().ShownPage().number, page);
    EXPECT_EQ(library.screen.List().Mark(), mark);
  }
}

TEST(LibraryScreen, LooksForBooksAgainOnlyWhereItFoundNoneAndTheReaderAsks) {
  Library library;
  for (const std::string& book : library.books) {
    ASSERT_EQ(library.device.storage.Remove("/books/" + book), bn::core::StorageStatus::kOk);
  }
  ASSERT_TRUE(library.desk.Start(library.device.stream, "library"));
  const auto enter = [&library](bool touch) {
    library.screen.Enter(true, 8, !touch);
    library.Settle();
    ASSERT_FALSE(library.screen.Done());
  };
  const auto touch = [&library](std::uint16_t across, std::uint16_t down, std::uint16_t liftAcross) {
    library.Finger(InputEventKind::kTouch, across, down);
    library.Finger(InputEventKind::kTouchLift, liftAcross, down);
    library.Settle();
  };
  enter(false);
  // There is no Back action, because this card does not have the open book.
  for (const Button button : {Button::kBack, Button::kUp, Button::kDown}) {
    library.Press(button);
    library.Settle();
    EXPECT_FALSE(library.screen.Done());
  }
  library.Press(Button::kConfirm);
  library.Settle();
  ASSERT_TRUE(library.screen.Done());
  EXPECT_TRUE(library.screen.Empty());
  EXPECT_EQ(library.screen.TabAsked(), LibraryTab::kLibrary);

  // A tap on the "Look again" row, or anywhere else outside the tabs, looks for
  // books again.
  for (const bool onRow : {true, false}) {
    enter(true);
    const auto& rows = library.screen.Spots().parts;
    ASSERT_EQ(rows.count, 1U);
    touch(20, 500, 600);  // A swipe from the edge does nothing.
    EXPECT_FALSE(library.screen.Done());
    const std::int32_t middle = (rows.rows[0].top + rows.rows[0].bottom) / 2;
    touch(500, static_cast<std::uint16_t>(onRow ? middle * 1000 / library.desk.panel.PageHeight() : 990), 500);
    ASSERT_TRUE(library.screen.Done());
    EXPECT_TRUE(library.screen.Empty());
  }

  // The tabs still work.
  enter(true);
  touch(500, 5, 500);
  ASSERT_TRUE(library.screen.Done());
  EXPECT_EQ(library.screen.TabAsked(), LibraryTab::kSettings);
  EXPECT_FALSE(library.screen.Empty());
  enter(false);
  library.Press(Button::kLeft);
  library.Settle();
  EXPECT_EQ(library.screen.TabAsked(), LibraryTab::kStats);
}

TEST(LibraryScreen, SwipingRightReturnsToTheOpenBookWithoutChoosingARow) {
  Library library;
  ASSERT_TRUE(library.desk.Start(library.device.stream, "library"));
  static_cast<void>(library.shelf.BeginOpen("Emma.epub"));
  library.screen.Enter(true, 8, false);
  library.Settle();
  ASSERT_TRUE(library.screen.Spots().back);
  library.Finger(InputEventKind::kTouch, 20, 210);
  library.Finger(InputEventKind::kTouchLift, 600, 220);
  library.Settle();
  ASSERT_TRUE(library.screen.Done());
  EXPECT_FALSE(library.screen.Chosen());
}

TEST(LibraryScreen, TurnsItsPagesWithUpAndDownAndShowsNoMarkWithoutARowOfButtons) {
  using Op = bn::test::FakeDisplay::Op;
  Library library;
  const std::vector<std::string> names = library.PutMany(30);
  ASSERT_TRUE(library.desk.Start(library.device.stream, "library"));
  library.screen.Enter(false, 8, false);
  library.Settle();
  const auto& display = library.device.display;
  EXPECT_EQ(WideLines(library), 2U) << "only the lines below the tabs and above Previous and Next";
  EXPECT_EQ(display.Count(Op::kRefresh), 1U);
  const std::size_t rows = library.Rows().size();
  EXPECT_EQ(library.Rows(), Labels(names, 0, rows));

  library.Press(Button::kDown);
  library.Settle();
  EXPECT_EQ(library.Rows(), Labels(names, rows, library.Rows().size()));
  EXPECT_EQ(WideLines(library), 2U);
  library.Press(Button::kUp);
  library.Settle();
  EXPECT_EQ(library.Rows(), Labels(names, 0, rows));
  EXPECT_EQ(display.Count(Op::kRefresh), 3U);

  // Back has no effect, because no book is open. A tap on the Library tab has
  // none either, because that tab is open.
  library.Press(Button::kBack);
  library.Settle();
  library.Finger(InputEventKind::kTouch, 100, 5);
  library.Finger(InputEventKind::kTouchLift, 100, 5);
  library.Settle();
  EXPECT_EQ(display.Count(Op::kRefresh), 3U);
  EXPECT_FALSE(library.screen.Done());
}

TEST(LibraryScreen, KeepsTheOldestPressesWhenMoreComeThanItKeeps) {
  Library library;
  const auto names = library.PutMany(60);
  ASSERT_TRUE(library.desk.Start(library.device.stream, "library"));
  library.screen.Enter(false, 8, true);
  for (int press = 0; press < 20; ++press) {
    library.Press(press < 16 ? Button::kDown : Button::kUp);
  }
  library.Settle();
  EXPECT_EQ(library.screen.List().Mark(), 16U);
}

TEST(LibraryScreen, HandsOnTheButtonsPressedAfterAChoiceAndNoTouch) {
  using enum InputEventKind;
  Library library;
  library.PutMany(60);
  ASSERT_TRUE(library.desk.Start(library.device.stream, "library"));
  static_cast<void>(library.shelf.BeginOpen("Emma.epub"));
  library.screen.Enter(true, 8, false);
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
  // The next screen does not receive the swipe and the tap, because the reader
  // made them on the library's page.
  const auto press = library.screen.NextInput().value_or(bn::core::InputEvent{});
  EXPECT_EQ(press.timeUs, 40U);
  EXPECT_EQ(press.button, Button::kDown);
  EXPECT_EQ(press.kind, kPress);
  EXPECT_FALSE(library.screen.NextInput());
}

TEST(LibraryScreen, ASecondLandingBeforeTheSwipedPageAppearsCannotChooseABook) {
  using enum InputEventKind;
  Library library;
  library.PutMany(60);
  ASSERT_TRUE(library.desk.Start(library.device.stream, "library"));
  library.screen.Enter(false, 8, false);
  library.Settle();
  const auto finger = [&library](InputEventKind kind, std::uint16_t down) { library.Finger(kind, 500, down); };
  finger(kTouch, 600);
  finger(kTouchLift, 300);
  finger(kTouch, 300);
  finger(kTouchLift, 300);
  library.Settle();
  ASSERT_FALSE(library.screen.Done());
  ASSERT_GT(library.screen.Spots().first, 0U);
  finger(kTouch, 300);
  finger(kTouchLift, 300);
  library.Settle();
  EXPECT_TRUE(library.screen.Chosen());
}

TEST(LibraryScreen, QueuesOneTurnPerSwipeAndStopsAtTheEnds) {
  using enum InputEventKind;
  Library library;
  const auto names = library.PutMany(60);
  ASSERT_TRUE(library.desk.Start(library.device.stream, "library"));
  library.screen.Enter(false, 8, false);
  library.Settle();
  const auto& spots = library.screen.Spots();
  const auto rows = spots.parts.count;
  ASSERT_GT(rows, 0U);
  ASSERT_LT(2 * rows, names.size());
  const auto swipe = [&library](std::uint16_t from, std::uint16_t to) {
    library.Finger(kTouch, 500, from);
    library.Finger(kTouchMove, 500, to);
    library.Finger(kTouchLift, 500, to);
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
  ASSERT_FALSE(spots.parts.Has(bn::ui::PartSpots::Part::kLater));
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
  library.screen.Enter(true, 8, true);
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
  library.screen.Enter(true, 8, true);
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
  library.screen.Enter(false, 8, false);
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
  library.screen.Enter(false, 8, true);
  library.Settle();
  ASSERT_EQ(library.screen.List().Source().MenuCount(0), names.size());
  const std::size_t pages = library.screen.List().ShownPage().pages;
  ASSERT_GT(pages, 10U);
  EXPECT_EQ(library.screen.Listings(), 1U);

  // Turn forward with Right through every page, and then to the first page
  // again.
  for (std::size_t turn = 1; turn <= pages; ++turn) {
    const bn::ui::Menu::Page page = library.screen.List().ShownPage();
    EXPECT_EQ(page.number, turn - 1);
    EXPECT_EQ(library.Rows(), Labels(names, page.first, page.count)) << "page " << page.number;
    library.Press(Button::kRight);
    library.Settle();
    EXPECT_LE(library.screen.Listings(), 1 + turn);
  }
  EXPECT_EQ(library.screen.List().ShownPage().number, 0U);

  // Move to the last book with Up, past the tabs, and then turn back through
  // every page with Left.
  library.Press(Button::kUp);
  library.Settle();
  EXPECT_EQ(library.screen.List().Mark(), 0U);
  library.Press(Button::kUp);
  library.Settle();
  EXPECT_EQ(library.screen.List().Mark(), names.size() - 1);
  for (std::size_t turn = 0; turn < pages; ++turn) {
    const bn::ui::Menu::Page page = library.screen.List().ShownPage();
    EXPECT_EQ(page.number, pages - 1 - turn);
    EXPECT_EQ(library.Rows(), Labels(names, page.first, page.count)) << "page " << page.number;
    library.Press(Button::kLeft);
    library.Settle();
  }

  // Down from the last row of the last page shows the first page again, with
  // the mark on the tabs, and then on the first row.
  const bn::ui::Menu::Page last = library.screen.List().ShownPage();
  ASSERT_EQ(last.number, pages - 1);
  for (std::size_t row = library.screen.List().Mark() - last.first; row < last.count; ++row) {
    library.Press(Button::kDown);
    library.Settle();
  }
  EXPECT_TRUE(library.device.Said("library: 1000 books, the mark on the tabs"));
  EXPECT_EQ(library.screen.List().ShownPage().number, 0U);
  library.Press(Button::kDown);
  library.Settle();
  EXPECT_EQ(library.screen.List().Mark(), 0U);
  EXPECT_EQ(library.Rows(), Labels(names, 0, library.screen.List().ShownPage().count));
}

TEST(LibraryScreen, SkipsTenPagesWhileLeftOrRightIsHeldAndStopsAtTheEndsOfTheList) {
  Library library;
  const std::vector<std::string> names = library.PutMany(250);
  ASSERT_TRUE(library.desk.Start(library.device.stream, "library"));
  library.screen.Enter(false, 8, false);
  library.Settle();
  const std::size_t pages = library.screen.List().ShownPage().pages;
  const std::size_t rows = library.screen.List().ShownPage().count;
  ASSERT_GT(pages, 40U);
  // Presses `button`, and sends its hold after the panel has shown page `pressed`.
  // Expects the skip to end on page `held`. Returns how many times the library
  // listed the folder for the skip.
  const auto hold = [&library, &names](Button button, std::size_t pressed, std::size_t held) {
    library.screen.OnInput({.button = button, .kind = InputEventKind::kPress});
    library.Settle();
    EXPECT_EQ(library.screen.List().ShownPage().number, pressed);
    const std::size_t listings = library.screen.Listings();
    library.screen.OnInput({.button = button, .kind = InputEventKind::kHold});
    library.Settle();
    library.screen.OnInput({.button = button, .kind = InputEventKind::kRelease});
    library.Settle();
    const bn::ui::Menu::Page page = library.screen.List().ShownPage();
    EXPECT_EQ(page.number, held);
    EXPECT_EQ(library.screen.List().Mark(), page.first);
    EXPECT_EQ(library.Rows(), Labels(names, page.first, page.count)) << "page " << page.number;
    return library.screen.Listings() - listings;
  };
  // Each listing keeps the next kMostListed names, and the hold moves nine pages,
  // so a skip needs at most this many listings.
  const std::size_t most = (10 * rows / LibraryScreen::kMostListed) + 1;
  std::size_t at = 0;
  for (; at + 10 < pages; at += 10) {
    EXPECT_LE(hold(Button::kRight, at + 1, at + 10), most) << "from page " << at;
  }
  // Fewer than ten pages remain.
  static_cast<void>(hold(Button::kRight, (at + 1) % pages, pages - 1));
  // On the last page, the press of Right wraps to the first page, and its hold
  // returns to the last.
  EXPECT_LE(hold(Button::kRight, 0, pages - 1), 1U);
  for (at = pages - 1; at > 10; at -= 10) {
    EXPECT_LE(hold(Button::kLeft, at - 1, at - 10), most) << "from page " << at;
  }
  if (at > 0) {
    static_cast<void>(hold(Button::kLeft, at - 1, 0));
  }
  EXPECT_LE(hold(Button::kLeft, pages - 1, 0), 1U);

  // Both the press and its hold wait in the queue.
  library.screen.OnInput({.button = Button::kRight, .kind = InputEventKind::kPress});
  library.screen.OnInput({.button = Button::kRight, .kind = InputEventKind::kHold});
  library.Settle();
  EXPECT_EQ(library.Rows(), Labels(names, 10 * rows, rows));
}

TEST(LibraryScreen, ReadsTheTitlesOfThePageThatAHoldEndsOnAndNoneOnTheWay) {
  using Op = bn::test::FakeDisplay::Op;
  TitledLibrary library(1000, kSmallPanel, 100);
  library.screen.Enter(false, 8, true);
  library.Settle();
  const std::size_t rows = library.screen.List().ShownPage().count;
  ASSERT_GT(library.screen.List().ShownPage().pages, 11U);
  library.screen.OnInput({.button = Button::kRight, .kind = InputEventKind::kPress});
  library.Settle();
  const std::size_t refreshes = library.device.display.Count(Op::kRefresh);
  library.device.storage.reads.clear();
  library.screen.OnInput({.button = Button::kRight, .kind = InputEventKind::kHold});
  for (int turn = 0; turn < 10000 && library.device.display.Count(Op::kRefresh) == refreshes; ++turn) {
    library.device.display.busy = false;
    library.screen.Tick();
  }
  EXPECT_EQ(library.screen.List().ShownPage().number, 10U);
  EXPECT_EQ(library.Rows(), library.Titles(10 * rows, rows)) << "its first drawing has them";
  library.Settle();
  EXPECT_EQ(library.device.display.Count(Op::kRefresh), refreshes + 1);
  // The library opens the page's books first, and then only other books whose
  // names it holds.
  std::vector<std::string> opened;
  for (const auto& read : library.device.storage.reads) {
    if (read.path.starts_with("/books/") && std::ranges::find(opened, read.path) == opened.end()) {
      opened.push_back(read.path);
    }
  }
  ASSERT_GE(opened.size(), rows);
  for (std::size_t row = 0; row < rows; ++row) {
    EXPECT_EQ(opened[row], "/books/" + library.names[(10 * rows) + row]);
  }
  const bn::reader::LibraryList& books = library.screen.Books();
  std::vector<std::string> held;
  for (std::size_t index = books.First(); index < books.First() + books.Held(); ++index) {
    held.push_back("/books/" + std::string(books.NameAt(index)));
  }
  EXPECT_TRUE(std::ranges::all_of(
      opened, [&held](const std::string& path) { return std::ranges::find(held, path) != held.end(); }));
}

TEST(LibraryScreen, TurnsOnlyOnePageAtAHoldInAListOfTenPagesOrFewer) {
  Library library;
  library.PutMany(20);
  ASSERT_TRUE(library.desk.Start(library.device.stream, "library"));
  library.screen.Enter(false, 8, false);
  library.Settle();
  const std::size_t pages = library.screen.List().ShownPage().pages;
  ASSERT_GT(pages, 3U);
  ASSERT_LE(pages, 10U);
  for (std::size_t turn = 1; turn <= pages; ++turn) {
    library.screen.OnInput({.button = Button::kRight, .kind = InputEventKind::kPress});
    library.Settle();
    library.screen.OnInput({.button = Button::kRight, .kind = InputEventKind::kHold});
    library.Settle();
    EXPECT_EQ(library.screen.List().ShownPage().number, turn % pages);
  }
}

TEST(LibraryScreen, OpensWithTheMarkOnTheOpenBookWhateverItsNameIs) {
  Library library;
  std::vector<std::string> names = library.PutMany(1000);
  ASSERT_TRUE(library.desk.Start(library.device.stream, "library"));
  const std::string open = names[677];
  names.erase(names.begin() + 677);
  std::vector<std::string> order = names;
  order.insert(order.begin(), open);
  static_cast<void>(library.shelf.BeginOpen(open));
  library.screen.Enter(true, 8, false);
  library.Settle();
  EXPECT_EQ(library.screen.Listings(), 1U);
  EXPECT_EQ(library.screen.List().Mark(), 0U);
  EXPECT_EQ(library.Rows(), Labels(order, 0, library.screen.List().ShownPage().count));
  library.Press(Button::kConfirm);
  library.Settle();
  EXPECT_EQ(library.screen.Chosen(), open);

  // If the open book's file is gone, the mark is on the first of the other
  // books.
  ASSERT_EQ(library.device.storage.Remove("/books/" + open), bn::core::StorageStatus::kOk);
  library.screen.Enter(true, 8, false);
  library.Settle();
  EXPECT_EQ(library.screen.List().Mark(), 0U);
  EXPECT_FALSE(library.screen.List().Source().MenuItemAt(0, 0).current);
  EXPECT_EQ(library.Rows(), Labels(names, 0, library.screen.List().ShownPage().count));
}

TEST(LibraryScreen, FindsTheOpenBookWhenOnlyTheCaseOfItsNameHasChanged) {
  Library library;
  library.PutMany(100);
  library.Put("Zebra.EPUB");
  ASSERT_TRUE(library.desk.Start(library.device.stream, "library"));
  static_cast<void>(library.shelf.BeginOpen("zebra.epub"));
  library.screen.Enter(true, 8, false);
  library.Settle();
  EXPECT_EQ(library.Rows().front(), "Zebra");
  EXPECT_TRUE(library.screen.List().Source().MenuItemAt(0, 0).current);
  // The list still has an open book after a listing that does not include it.
  while (library.screen.Listings() == 1) {
    library.Press(Button::kRight);
    library.Settle();
  }
  EXPECT_TRUE(library.screen.List().Source().MenuItemAt(0, 0).current);
  library.Press(Button::kConfirm);
  library.Settle();
  EXPECT_TRUE(library.screen.Done());

  library.screen.Enter(true, 8, false);
  library.Press(Button::kConfirm);
  library.Settle();
  EXPECT_EQ(library.screen.Chosen(), "Zebra.EPUB");
}

TEST(LibraryScreen, PutsTheExactNameOfTheOpenBookBeforeItsOtherSpellings) {
  Library library;
  library.Put("PERSUASION.epub");
  library.Put("persuasion.epub");
  ASSERT_TRUE(library.desk.Start(library.device.stream, "library"));
  static_cast<void>(library.shelf.BeginOpen("persuasion.epub"));
  library.screen.Enter(true, 8, false);
  library.Settle();
  EXPECT_EQ(library.screen.Books().NameAt(0), "persuasion.epub");
  EXPECT_EQ(library.screen.Books().NameAt(1), "PERSUASION.epub");
  EXPECT_EQ(library.screen.Books().NameAt(2), "Persuasion.EPUB");
  EXPECT_EQ(library.screen.Books().NameAt(3), "Emma.epub");
}

TEST(LibraryScreen, ShowsANoteWhereTheCardFailsAsItTurnsAPage) {
  Library library;
  library.PutMany(100);
  ASSERT_TRUE(library.desk.Start(library.device.stream, "library"));
  library.screen.Enter(false, 8, false);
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
  library.screen.Enter(false, 8, false);
  for (int turn = 0; turn < 10 && library.device.storage.directoryOpens == 0; ++turn) {
    library.screen.Tick();
  }
  EXPECT_EQ(library.device.storage.directoryOpens, 1);
  EXPECT_EQ(library.device.storage.directoryCloses, 0);
  library.screen.Sleep();
  library.Settle();
  EXPECT_TRUE(library.screen.Resting());
  EXPECT_EQ(library.device.storage.directoryCloses, 1);
}

}  // namespace
