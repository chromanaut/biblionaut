#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

#include "books/book_shelf.h"
#include "books/library_index.h"
#include "books/library_place.h"
#include "books/listed_book.h"
#include "books/reading_order.h"
#include "books/title_reader.h"
#include "books/work_policy.h"
#include "core/clock.h"
#include "core/input.h"
#include "core/storage.h"
#include "core/trace_stream.h"
#include "library/library_covers.h"
#include "library/library_tabs.h"
#include "ui/desk.h"
#include "ui/menu.h"
#include "ui/menu_drawer.h"
#include "ui/menu_session.h"
#include "ui/panel_cycle.h"
#include "ui/part_spots.h"
#include "ui/row_picture.h"
#include "ui/screen_input.h"

namespace bn::reader {

// The menu of books in the library and in the desktop's preview of it. The list
// knows how many books there are, but holds the names of only some, from the
// position `first` in the library's order (books/reading_order.h). A row
// outside that range has no label.
//
// If the first book is the open book, it has its own heading, and the other
// books are under a second heading. The open book's row also shows a progress
// bar and the part of the book that the reader is in.
class LibraryList final : public ui::MenuSource {
 public:
  // `held` must stay valid while the list uses it, until the next Set(),
  // Forget(), or Clear().
  void Set(std::size_t books, std::size_t first, std::span<const ListedBook> held, bool openFirst) noexcept {
    books_ = books;
    first_ = first;
    held_ = held;
    openFirst_ = openFirst;
    chosen_.reset();
  }
  bool OpenFirst() const noexcept { return openFirst_; }
  // Returns whether the list holds the `count` books from position `first`.
  bool Holds(std::size_t first, std::size_t count) const noexcept {
    return first >= first_ && first + count <= first_ + held_.size();
  }
  // Returns the position of the first book that the list holds.
  std::size_t First() const noexcept { return first_; }
  // Returns how many books the list holds.
  std::size_t Held() const noexcept { return held_.size(); }
  // Returns the `count` books from position `first`. Holds() must be true for
  // them.
  std::span<const ListedBook> Books(std::size_t first, std::size_t count) const noexcept {
    return held_.subspan(first - first_, count);
  }
  // Sets the index's rows for the books from position `first`. `rows` must stay
  // valid until the next UseRows(), Forget(), or Clear().
  void UseRows(std::size_t first, std::span<const BookRow> rows) noexcept {
    rowsFirst_ = first;
    rows_ = rows;
  }
  // Sets the title of the part of the open book that the reader is in. `part`
  // must stay valid until the next UsePart() or Clear().
  void UsePart(std::string_view part) noexcept { part_ = part; }
  // Sets the pictures of the rows from position `first`
  // (LibraryCovers::Picture()). `pictures` must stay valid until the next
  // UsePictures(), Forget(), or Clear().
  void UsePictures(std::size_t first, std::span<const std::optional<ui::RowPicture>> pictures) noexcept {
    picturesFirst_ = first;
    pictures_ = pictures;
  }
  // Returns the book at position `index`, or null if the list does not hold it.
  const ListedBook* At(std::size_t index) const noexcept { return Holds(index, 1) ? &held_[index - first_] : nullptr; }
  // Returns the name of that book's EPUB, or nothing.
  std::string_view NameAt(std::size_t index) const noexcept {
    const ListedBook* book = At(index);
    return book == nullptr ? std::string_view() : std::string_view(book->name);
  }
  // Returns the position of the book that the reader chose, if any.
  std::optional<std::size_t> Chosen() const noexcept { return chosen_; }
  // Discards the books and their rows, but keeps the number of books.
  void Forget() noexcept {
    held_ = {};
    rows_ = {};
    pictures_ = {};
  }
  void Clear() noexcept {
    Set(0, 0, {}, false);
    rows_ = {};
    part_ = {};
    pictures_ = {};
  }
  std::string MenuTitle(std::uint16_t) const override { return "Books"; }
  std::size_t MenuCount(std::uint16_t) const override { return books_; }
  std::size_t MenuMark(std::uint16_t) const override { return 0; }
  bool MenuAllSecond(std::uint16_t) const override { return !openFirst_; }
  ui::MenuItem MenuItemAt(std::uint16_t, std::size_t index) const override;
  ui::MenuHeading MenuHeadingAt(std::uint16_t, std::size_t index) const override;
  ui::MenuText MenuTextAt(std::uint16_t, std::size_t index) const override;
  std::string_view MenuVerb(std::uint16_t) const override { return "Open"; }
  ui::MenuAfter MenuChoose(std::uint16_t, std::size_t index) override;

 private:
  std::size_t books_ = 0;
  std::size_t first_ = 0;
  std::span<const ListedBook> held_;
  bool openFirst_ = false;
  std::optional<std::size_t> chosen_;
  std::size_t rowsFirst_ = 0;
  std::span<const BookRow> rows_;
  std::string_view part_;
  std::size_t picturesFirst_ = 0;
  std::span<const std::optional<ui::RowPicture>> pictures_;
};

// The last book that the reader read, if the device started in the library and
// the shelf has therefore not opened it.
struct LastBook {
  std::string_view name = "";  // The name of its EPUB.
  std::string_view part = "";  // The title of the part that the reader was in.
};

// The Library tab: the books on the card, one page at a time. docs/screens.md
// (The library) and docs/library-cover.md explain the design.
//
// Call Enter() once the desk is free, and then Tick() in each turn of the loop
// until Done(). Chosen(), TabAsked(), and Empty() then return what the reader
// chose. By then the library has freed the desk and its memory, and the panel
// has finished its refresh, so the caller can open a book.
//
// The library can draw a page several times: first with the data from the
// index, and again once it has read missing titles from the EPUBs and made the
// covers. It acts on a press, a listing, or sleep before it continues with
// titles or covers.
//
// Used by one task.
class LibraryScreen final {
 public:
  // How long the first drawing of a page waits for titles. An X4 reads about
  // three books in this time (calculated), so a page with a few new books needs
  // only one drawing for its titles.
  static constexpr std::uint64_t kTitleWaitUs = 150'000;
  // How long one turn works on titles or covers while the first drawing waits
  // for them. The last step can end later.
  static constexpr std::uint64_t kTitleTurnUs = WorkPolicy::kForegroundUs;
  // The same after the first drawing. It is shorter, so that the loop returns
  // sooner to the panel and the input.
  static constexpr std::uint64_t kBackgroundTurnUs = WorkPolicy::kBackgroundUs;
  // The least time between two drawings of a page while some covers are ready
  // and others are not. It is several times as long as a refresh, so that new
  // covers appear in a few groups. An X4 finds a whole page of covers in the
  // cache in less time, so those appear together.
  static constexpr std::uint64_t kCoverShowUs = 3'000'000;
  // How long the panel must show a page before the library draws it again with
  // its covers (docs/library-cover.md, When the library makes covers).
  static constexpr std::uint64_t kCoverPauseUs = 700'000;

  // The most books that the library lists at once.
  static constexpr std::size_t kMostListed = ui::PartSpots::kMostRows;
  static_assert(kMostListed <= BookShelf::kMostListed);

  LibraryScreen(ui::Desk& desk, BookShelf& shelf, core::Storage& storage, core::Clock& clock,
                core::TraceStream& stream) noexcept;
  LibraryScreen(const LibraryScreen&) = delete;
  LibraryScreen& operator=(const LibraryScreen&) = delete;
  ~LibraryScreen() = default;

  // Ends work on titles and covers early while `input` has an event. `input`
  // must outlast this object.
  void WatchInput(const core::Input& input) noexcept { pendingInput_ = &input; }

  // Begins to show the library. The desk must have started. The first book is
  // the one that the shelf has open if `open` is true, and otherwise `last` if
  // it has a name. Without either, there is no Back action. `hints` is whether
  // the device has a row of buttons. The texts of `last` must stay valid until
  // Done(). The library opens on the page and the row of `place`. Before this
  // call, pass the open book to Index() and Covers().
  void Enter(bool open, std::uint16_t margin, bool hints, const LastBook& last = {},
             const LibraryPlace& place = {}) noexcept;
  // Returns the page shown and the row of the mark, for a later Enter(). The
  // place stays valid after Done() and during sleep.
  const LibraryPlace& Place() const noexcept { return place_; }
  LibraryIndex& Index() noexcept { return index_; }
  LibraryCovers& Covers() noexcept { return covers_; }
  const LibraryCovers& Covers() const noexcept { return covers_; }
  // Shows a warning about the card instead of the library, until the device
  // restarts.
  void ShowCardWarning(std::uint16_t margin) noexcept;
  bool CardWarning() const noexcept { return cardWarning_; }
  void OnInput(const core::InputEvent& event) noexcept;
  void Tick() noexcept;
  // Returns the next press that came after the choice, for the next screen.
  std::optional<core::InputEvent> NextInput() noexcept { return input_.NextInput(); }
  void Sleep() noexcept;
  bool Sleeping() const noexcept { return !cycle_.Awake(); }
  bool Resting() const noexcept { return cycle_.Resting(); }
  bool Idle() const noexcept;
  bool WorkWaiting() const noexcept;
  // Returns whether the panel has shown the library or the warning, or has
  // failed (Screen::ReadyForTouch()).
  bool ReadyForTouch() const noexcept { return cycle_.ReadyForTouch(); }
  // Returns the press that ended the library.
  const core::InputEvent& LastInput() const noexcept { return last_; }
  bool Done() const noexcept { return done_; }
  // Returns the name of the book to open, once Done(). It returns nothing if
  // the reader pressed Back, chose another tab (TabAsked()), or asked the
  // library to look for books again (Empty()).
  std::optional<std::string_view> Chosen() const noexcept {
    return chosen_ ? std::optional<std::string_view>(name_) : std::nullopt;
  }
  // Returns whether the library found no books to show, and the reader asked it
  // to look again.
  bool Empty() const noexcept { return empty_; }
  // Returns the tab that the reader chose, or kLibrary.
  LibraryTab TabAsked() const noexcept { return tabAsked_; }
  const ui::Menu& List() const noexcept { return menu_.TheMenu(); }
  const LibraryList& Books() const noexcept { return list_; }
  const ui::MenuDrawer::Spots& Spots() const noexcept { return menu_.Spots(); }
  // Returns the order of the books. It is empty once Done().
  const ReadingOrder& Order() const noexcept { return order_; }
  // Returns how many times the library has listed the books folder since
  // Enter().
  std::size_t Listings() const noexcept { return listings_; }

 private:
  // Prepares to draw the page with the mark. Lists the books folder first if
  // the list does not hold the page's books.
  void ShowMark() noexcept;
  // Sets place_ to `page`, which contains the mark. The list must hold the books
  // of the page.
  void KeepPlace(const ui::Menu::Page& page) noexcept;
  // Prepares to draw the note that there are no books to show.
  void ShowNote() noexcept;
  // Begins the first listing, once the index has filled in order_.
  void OrderRead() noexcept;
  void BeginListing(const BookShelf::Window& window) noexcept;
  // Uses the result of a listing.
  void Listed(core::StorageStatus status) noexcept;
  // Begins to read the index's rows for `page`, whose books the list must hold.
  void BeginRows(const ui::Menu::Page& page) noexcept;
  void RowsRead() noexcept;
  void SaveOpenBook() noexcept;
  // The state of reading titles: looking for the next book that needs one,
  // reading it, or ready to save it.
  enum class Titles : std::uint8_t { kIdle, kFind, kRead, kSave };
  // Returns the book at titleAt_.
  const ListedBook& TitleBook() const noexcept;
  // Does one step of reading titles. Returns false to end the turn's work.
  bool TitleStep() noexcept;
  // Returns whether the library still has to read a title for the page.
  bool PageNeedsTitles() const noexcept;
  // Returns whether the first drawing of the page must wait for titles, or for
  // LibraryCovers to find out whether the open book has a cover.
  bool WaitsForMore(std::uint64_t now) const noexcept;
  // Returns whether titles or covers are ready that the page on the panel
  // lacks.
  bool MoreToShow() const noexcept;
  // Returns whether it is time to draw the page again with those titles or
  // covers. Titles wait only until the library has read all the page's titles.
  // Covers wait for kCoverPauseUs, and for kCoverShowUs while others are made.
  bool ShowsMore(std::uint64_t now) const noexcept;
  // Adds the title that title_ has read to the index, and continues with the
  // next book.
  void TitleRead() noexcept;
  // Stops reading titles.
  void EndTitles() noexcept;
  // Begins the covers of the page, once its rows are known.
  void BeginCovers() noexcept;
  // Stops reading titles and making covers.
  void EndExtras() noexcept;
  // Draws the page. `change` is how it differs from the page on the panel.
  void Draw(ui::GlyphPanel::Change change = ui::GlyphPanel::Change::kTurn) noexcept;
  void DrawEmpty() noexcept;
  void Take(const ui::ScreenPress& press) noexcept;
  // Stops reading titles and making covers, and discards the covers shown.
  void PanelFailed() noexcept;
  // Returns whether there is work other than titles and covers.
  bool WorkDue() const noexcept;
  // The kinds of work that can run while the panel refreshes.
  enum class Background : std::uint8_t { kNone, kIndex, kSave, kCover, kTitle };
  Background NextBackground() const noexcept;
  void BackgroundTurn(Background work, std::uint64_t now) noexcept;

  ui::Desk& desk_;
  BookShelf& shelf_;
  core::Clock& clock_;
  core::TraceStream& stream_;
  const core::Input* pendingInput_ = nullptr;
  LibraryList list_;
  ReadingOrder order_;
  LibraryIndex index_;
  // The page whose rows index_ has read or is reading.
  std::size_t rowsFirst_ = 0;
  std::size_t rowsCount_ = 0;
  TitleReader title_;
  // The next book that may need its title read, as an offset from the first
  // book of the page. After the last book that the list holds, it continues
  // with the first.
  std::size_t titleAt_ = 0;
  std::uint64_t waitUntil_ = 0;  // The time until which the first drawing waits.
  // For the log: how many titles the library has read, and since when.
  std::size_t titlesRead_ = 0;
  std::uint64_t titlesSince_ = 0;
  LibraryCovers covers_;
  // The picture of each row in the last drawing of the page, or nothing before
  // the first drawing. If a row has nothing here, Draw() draws an empty frame
  // first, even if the cover is ready.
  std::array<std::optional<ui::RowPicture>, LibraryCovers::kMostRows> shownCovers_{};
  ui::MenuSession menu_{list_};
  ui::ScreenInput input_;
  std::uint16_t margin_ = 0;
  core::StorageStatus status_ = core::StorageStatus::kOk;
  core::InputEvent last_{};
  bool chosen_ = false;  // Whether the reader chose a book.
  // The name of that book. The constructor reserves space for the longest name,
  // so that this is allocated only once.
  std::string name_;
  std::string_view lastPart_;       // LastBook::part.
  LibraryPlace place_;              // Place().
  bool orderDue_ = false;           // Whether index_ is filling in order_.
  bool listing_ = false;            // Whether the shelf is listing the books folder.
  bool entering_ = false;           // Whether this is the first listing. Listed() then moves the mark to place_.
  std::uint64_t listingSince_ = 0;  // When the library began to read the order or to list the folder.
  std::size_t listings_ = 0;
  bool rowsDue_ = false;  // Whether index_ is reading the rows of the page.
  Titles titles_ = Titles::kIdle;
  bool titlesToShow_ = false;  // Whether the library has read titles of the page since it drew the page.
  bool drawDue_ = false;       // Whether the page needs its first drawing, or another because the mark moved.
  std::uint64_t drawnAt_ = 0;  // When the library last drew the page.
  ui::PanelCycle cycle_;
  bool cardWarning_ = false;
  bool done_ = false;
  bool empty_ = false;
  LibraryTab tabAsked_ = LibraryTab::kLibrary;
};

}  // namespace bn::reader
