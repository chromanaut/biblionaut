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

// The list of books that the library shows, which the desktop's preview of
// the library shows too: how many books there are, those whose rows it holds,
// from the place `first` in the library's order (books/reading_order.h), and
// whether the first book of all is the open one. That book then has a heading of
// its own, and its row says also which part of the book the reader is in, and
// shows how much has been read as a bar. The others are under a second heading.
// Each row can show its book's cover.
// A row whose book it does not hold has no label.
class LibraryList final : public ui::MenuSource {
 public:
  void Set(std::size_t books, std::size_t first, std::span<const ListedBook> held, bool openFirst) noexcept {
    books_ = books;
    first_ = first;
    held_ = held;
    openFirst_ = openFirst;
    chosen_.reset();
  }
  bool OpenFirst() const noexcept { return openFirst_; }
  // Whether it holds the `count` books from the place `first`.
  bool Holds(std::size_t first, std::size_t count) const noexcept {
    return first >= first_ && first + count <= first_ + held_.size();
  }
  // The place of the first book that it holds, and how many it holds.
  std::size_t First() const noexcept { return first_; }
  std::size_t Held() const noexcept { return held_.size(); }
  // The `count` books from the place `first`. It must hold them.
  std::span<const ListedBook> Books(std::size_t first, std::size_t count) const noexcept {
    return held_.subspan(first - first_, count);
  }
  // What is known of the books from the place `first` (books/library_index.h).
  // `rows` must outlast the list's use of them.
  void UseRows(std::size_t first, std::span<const BookRow> rows) noexcept {
    rowsFirst_ = first;
    rows_ = rows;
  }
  // The title of the part of the open book that the reader is in, for that book's
  // row. It must outlast the list's use of it.
  void UsePart(std::string_view part) noexcept { part_ = part; }
  // What the rows from the place `first` have for a picture
  // (library/library_covers.h). `pictures` must outlast the list's use of them.
  void UsePictures(std::size_t first, std::span<const std::optional<ui::RowPicture>> pictures) noexcept {
    picturesFirst_ = first;
    pictures_ = pictures;
  }
  // The book at `index`, or null where it does not hold it; and its name, or
  // nothing.
  const ListedBook* At(std::size_t index) const noexcept { return Holds(index, 1) ? &held_[index - first_] : nullptr; }
  std::string_view NameAt(std::size_t index) const noexcept {
    const ListedBook* book = At(index);
    return book == nullptr ? std::string_view() : std::string_view(book->name);
  }
  // The place of the book chosen, if any.
  std::optional<std::size_t> Chosen() const noexcept { return chosen_; }
  // Forgets the books that it holds, and keeps how many there are.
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

// The book read last, where the shelf has not opened it since the device started in
// the library: its EPUB's name, and the title of the part of it that the reader was
// in, which LibraryIndex::OpenPart() has of an open book.
struct LastBook {
  std::string_view name = "";
  std::string_view part = "";
};

// The books on the card, one page at a time: the open book, then the others that
// have been read, the one read last first, and then those that have not, by their
// names. As the library enters, it reads from its index when each book was read,
// and keeps that order until it ends. The library keeps only the
// names of the books on the page it shows, or about to show: for each other
// page, it lists the books folder again (BookShelf::BeginList()), and draws
// the page once the listing ends. It frees the names as it ends. The caller
// opens a book only after the panel has finished showing the library.
//
// It reads the title and the author of a book that has never been opened from
// its EPUB, and finds its cover there (books/title_reader.h), once, and has the
// index keep them, and again where another file has taken the EPUB's place. It
// waits kTitleWaitUs for those of the page that it is about to draw. Any that
// take longer it reads while the panel shows the page with the names of the
// files, and then draws the page again, once. After that it reads those of the
// other books whose names it holds, so that the next page has its titles when it
// first appears. A press, a listing and sleep come before all of that.
//
// The covers of the page's books (library/library_covers.h) come with a second
// drawing of the page. The first has an empty frame in the place of each, also
// where the cover is ready. A fast refresh does not clear what the panel showed
// there before, such as the menu, from under the cover's grays; after the first
// drawing, there is only paper. The library gets the covers ready after the page's
// titles, and draws the page again once for all of them, or every kCoverShowUs
// while some still have to be made. A press during a refresh waits for its end, so
// the library draws the covers only once the panel has shown the page for
// kCoverPauseUs: a reader who turns quickly through the pages never waits for them.
class LibraryScreen final {
 public:
  // How long a page waits for titles: about as long as three books take on an X4
  // (calculated), so that a page with a few new books is drawn only once.
  static constexpr std::uint64_t kTitleWaitUs = 150'000;
  // How long it works on titles, or on covers, in one turn, but for the end of
  // the last step.
  static constexpr std::uint64_t kTitleTurnUs = WorkPolicy::kForegroundUs;
  // Once the page need not wait, return sooner to the panel and input.
  static constexpr std::uint64_t kBackgroundTurnUs = WorkPolicy::kBackgroundUs;
  // How long the page stays as it was drawn while covers are ready and others are
  // still being made. It is several times as long as a refresh, so that a page of
  // covers that all have to be made fills in a few steps. Covers that the card has
  // take less than this for a whole page, and come in one.
  static constexpr std::uint64_t kCoverShowUs = 3'000'000;
  // How long the panel has shown a page, without a press, before the library draws
  // it again with its covers. On an X4 their refresh then begins about 1.6 s after
  // the press that turned to the page (calculated).
  static constexpr std::uint64_t kCoverPauseUs = 700'000;

  // The most books that the library lists at once.
  static constexpr std::size_t kMostListed = ui::PartSpots::kMostRows;
  static_assert(kMostListed <= BookShelf::kMostListed);

  LibraryScreen(ui::Desk& desk, BookShelf& shelf, core::Storage& storage, core::Clock& clock,
                core::TraceStream& stream) noexcept;
  LibraryScreen(const LibraryScreen&) = delete;
  LibraryScreen& operator=(const LibraryScreen&) = delete;
  ~LibraryScreen() = default;

  // The application's queue can receive a press during a title or cover read.
  void WatchInput(const core::Input& input) noexcept { pendingInput_ = &input; }

  // The desk has started. The mark begins on the first book, which is the one
  // that the shelf has open, if `open`. Otherwise it is `last`, if it has a
  // name. The list shows either as the open book. Without one there is no Back
  // action. The texts of `last` must stay as they are until the library ends.
  void Enter(bool open, std::uint16_t margin, bool touch, bool hints, const LastBook& last = {}) noexcept;
  // What the rows show of each book. The screen switcher tells it which book is
  // open before the library enters.
  LibraryIndex& Index() noexcept { return index_; }
  // The covers, which the switcher tells of the open book too.
  LibraryCovers& Covers() noexcept { return covers_; }
  const LibraryCovers& Covers() const noexcept { return covers_; }
  // Replaces any listing or refresh with a warning until restart.
  void ShowCardWarning(std::uint16_t margin) noexcept;
  bool CardWarning() const noexcept { return cardWarning_; }
  void OnInput(const core::InputEvent& event) noexcept;
  void Tick() noexcept;
  // Presses after a choice belong to the screen that it opens.
  std::optional<core::InputEvent> NextInput() noexcept { return input_.NextInput(); }
  void Sleep() noexcept;
  bool Sleeping() const noexcept { return !cycle_.Awake(); }
  bool Resting() const noexcept { return cycle_.Resting(); }
  bool Idle() const noexcept;
  bool WorkWaiting() const noexcept;
  // Whether the panel has shown the library, or a warning in its place, or has
  // failed (Screen::ReadyForTouch()).
  bool ReadyForTouch() const noexcept { return cycle_.ReadyForTouch(); }
  // Once Done(), the desk is free and Chosen() holds the name of the book to
  // open. It holds nothing for Back, for another tab (TabAsked()), or where the library is to look for books again
  // (Empty()).
  const core::InputEvent& LastInput() const noexcept { return last_; }
  bool Done() const noexcept { return done_; }
  std::optional<std::string_view> Chosen() const noexcept {
    return chosen_ ? std::optional<std::string_view>(name_) : std::nullopt;
  }
  // Whether the library ended because the reader asked it to look again, on its
  // note that it found no books, or no card or folder to read.
  bool Empty() const noexcept { return empty_; }
  // The destination tab, or kLibrary when no tab was requested.
  LibraryTab TabAsked() const noexcept { return tabAsked_; }
  // Whether the reader last used the screen, and not a button.
  bool Touched() const noexcept { return menu_.Frame().touch; }
  const ui::Menu& List() const noexcept { return menu_.TheMenu(); }
  const LibraryList& Books() const noexcept { return list_; }
  const ui::MenuDrawer::Spots& Spots() const noexcept { return menu_.Spots(); }
  // The order that it lists the books in, whose memory it frees as it ends.
  const ReadingOrder& Order() const noexcept { return order_; }
  // How many times the library has listed the books folder since it entered.
  std::size_t Listings() const noexcept { return listings_; }

 private:
  // Draws the page that holds the mark if the list holds its books, and
  // otherwise begins listing them.
  void ShowMark() noexcept;
  // Has the note drawn that there are no books to list, under the tabs.
  void ShowNote() noexcept;
  // The index has read when each book was read.
  void OrderRead() noexcept;
  void BeginListing(const BookShelf::Window& window) noexcept;
  void Listed(core::StorageStatus status) noexcept;
  // Reads what is known of the books on `page`, whose names the list holds, and
  // then has the page drawn.
  void BeginRows(const ui::Menu::Page& page) noexcept;
  void RowsRead() noexcept;
  void SaveOpenBook() noexcept;
  // The page's books come first, then the other books held by the list.
  enum class Titles : std::uint8_t { kIdle, kFind, kRead, kSave };
  const ListedBook& TitleBook() const noexcept;
  bool TitleStep() noexcept;
  // Whether a title of the page shown is still to be read.
  bool PageNeedsTitles() const noexcept;
  // Whether the page to be drawn waits for its titles, or to know whether its first
  // row has room for a cover.
  bool WaitsForMore(std::uint64_t now) const noexcept;
  // Whether the page shown lacks titles or covers that are ready, and whether it is
  // time to draw it again with them: with titles at once, and with covers after a
  // pause.
  bool MoreToShow() const noexcept;
  bool ShowsMore(std::uint64_t now) const noexcept;
  void TitleRead() noexcept;
  // Ends the reading of titles, because there are no more, or for something else.
  void EndTitles() noexcept;
  // Begins the covers of the page whose rows it has read.
  void BeginCovers() noexcept;
  // Ends the reading of titles, and gives up the covers that are not ready.
  void EndExtras() noexcept;
  // Draws the page, which follows the one on the panel as `change` states.
  void Draw(ui::GlyphPanel::Change change = ui::GlyphPanel::Change::kTurn) noexcept;
  void DrawEmpty() noexcept;
  void Take(const ui::ScreenPress& press) noexcept;
  // Gives up what came with the page that the panel failed on.
  void PanelFailed() noexcept;
  // Work other than covers and titles that keeps the loop running.
  bool WorkDue() const noexcept;
  // Work that can run while the panel refreshes. A cover blocked on a worker
  // still owns the shared memory until a turn collects it or cancels it.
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
  // The books on the page whose rows it has read, or is reading.
  std::size_t rowsFirst_ = 0;
  std::size_t rowsCount_ = 0;
  TitleReader title_;
  // Whose title is next, counted from the first book of the page around the
  // books that the list holds; and until when the page waits for its own.
  std::size_t titleAt_ = 0;
  std::uint64_t waitUntil_ = 0;
  // How many it has read since it last had nothing to read, and since when.
  std::size_t titlesRead_ = 0;
  std::uint64_t titlesSince_ = 0;
  LibraryCovers covers_;
  // What each row of the page had for a picture as the page was last drawn, or
  // nothing before that. A row that had one shows only that, or paper, in its place.
  std::array<std::optional<ui::RowPicture>, LibraryCovers::kMostRows> shownCovers_{};
  ui::MenuSession menu_{list_};
  ui::ScreenInput input_;
  std::uint16_t margin_ = 0;
  core::StorageStatus status_ = core::StorageStatus::kOk;
  core::InputEvent last_{};
  // Whether a book was chosen, and its name, which has room for the longest
  // name from the start, so that the library allocates it only once.
  bool chosen_ = false;
  std::string name_;
  // The title of the part of the book read last, where the shelf has none open.
  std::string_view lastPart_;
  // The index is reading the order of the books; a listing is under way, and
  // whether it is the first since the library entered, which places the mark;
  // when either began, and how many listings there have been.
  bool orderDue_ = false;
  bool listing_ = false;
  bool entering_ = false;
  std::uint64_t listingSince_ = 0;
  std::size_t listings_ = 0;
  // The index is reading the rows of the page to be drawn; there may be titles
  // to read; and some of the page's have come since it was drawn, which was at
  // `drawnAt_`.
  bool rowsDue_ = false;
  Titles titles_ = Titles::kIdle;
  bool titlesToShow_ = false;
  bool drawDue_ = false;
  std::uint64_t drawnAt_ = 0;
  ui::PanelCycle cycle_;
  bool cardWarning_ = false;
  bool done_ = false;
  bool empty_ = false;
  LibraryTab tabAsked_ = LibraryTab::kLibrary;
};

}  // namespace bn::reader
