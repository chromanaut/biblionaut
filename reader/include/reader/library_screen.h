#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

#include "core/clock.h"
#include "core/input.h"
#include "core/storage.h"
#include "core/trace_stream.h"
#include "reader/book_input.h"
#include "reader/book_shelf.h"
#include "reader/desk.h"
#include "reader/library_index.h"
#include "reader/menu.h"
#include "reader/menu_drawer.h"
#include "reader/menu_session.h"
#include "reader/row_spots.h"

namespace bn::reader {

// The list of books that the library shows, which the desktop's preview of
// the library shows too: how many books there are, the names of those whose
// rows it holds, from the place `first` in the order of names, and the place
// of the open book, if any. A row whose name it does not hold has no label.
class LibraryList final : public MenuSource {
 public:
  void Set(std::size_t books, std::size_t first, std::span<const std::string> names,
           std::optional<std::size_t> current) noexcept {
    books_ = books;
    first_ = first;
    names_ = names;
    current_ = current;
    chosen_.reset();
  }
  // Whether it holds the names of the `count` books from the place `first`.
  bool Holds(std::size_t first, std::size_t count) const noexcept {
    return first >= first_ && first + count <= first_ + names_.size();
  }
  // The names of those books. It must hold them.
  std::span<const std::string> Names(std::size_t first, std::size_t count) const noexcept {
    return names_.subspan(first - first_, count);
  }
  // What is known of the books from the place `first` (reader/library_index.h).
  // `rows` must outlast the list's use of them.
  void UseRows(std::size_t first, std::span<const BookRow> rows) noexcept {
    rowsFirst_ = first;
    rows_ = rows;
  }
  // The name of the book at `index`, or nothing where it does not hold it.
  std::string_view NameAt(std::size_t index) const noexcept {
    return Holds(index, 1) ? std::string_view(names_[index - first_]) : std::string_view();
  }
  // The place of the book chosen, if any.
  std::optional<std::size_t> Chosen() const noexcept { return chosen_; }
  // Forgets the names, and keeps how many books there are.
  void Forget() noexcept {
    names_ = {};
    rows_ = {};
  }
  void Clear() noexcept {
    Set(0, 0, {}, std::nullopt);
    rows_ = {};
  }
  std::string MenuTitle(std::uint16_t) const override { return "Books"; }
  std::size_t MenuCount(std::uint16_t) const override { return books_; }
  std::size_t MenuMark(std::uint16_t) const override { return current_.value_or(0); }
  bool MenuAllSecond(std::uint16_t) const override { return true; }
  MenuItem MenuItemAt(std::uint16_t, std::size_t index) const override;
  MenuText MenuTextAt(std::uint16_t, std::size_t index) const override;
  std::string_view MenuVerb(std::uint16_t) const override { return "Open"; }
  MenuAfter MenuChoose(std::uint16_t, std::size_t index) override;

 private:
  std::size_t books_ = 0;
  std::size_t first_ = 0;
  std::span<const std::string> names_;
  std::optional<std::size_t> current_;
  std::optional<std::size_t> chosen_;
  std::size_t rowsFirst_ = 0;
  std::span<const BookRow> rows_;
};

// The books on the card, one page at a time. The library keeps only the
// names of the books on the page it shows, or about to show: for each other
// page, it lists the books folder again (BookShelf::BeginList()), and draws
// the page once the listing ends. It frees the names as it ends. The caller
// opens a book only after the panel has finished showing the library.
class LibraryScreen final {
 public:
  // The most books that the library lists at once: a page's on either side
  // of the open book as it enters.
  static constexpr std::size_t kMostListed = (2 * RowSpots::kMostRows) - 1;
  static_assert(kMostListed <= BookShelf::kMostListed);

  LibraryScreen(Desk& desk, BookShelf& shelf, core::Storage& storage, core::Clock& clock,
                core::TraceStream& stream) noexcept;
  LibraryScreen(const LibraryScreen&) = delete;
  LibraryScreen& operator=(const LibraryScreen&) = delete;
  ~LibraryScreen() = default;

  // The desk has started. The mark begins on the book that the shelf has
  // open, if any, and otherwise on the first book. Without an open book there
  // is no Back action.
  void Enter(bool open, std::uint16_t margin, bool touch, bool hints) noexcept;
  // What the rows show of each book. The shell tells it which book is open
  // before the library enters.
  LibraryIndex& Index() noexcept { return index_; }
  // Replaces any listing or refresh with a warning until restart.
  void ShowCardWarning(std::uint16_t margin) noexcept;
  bool CardWarning() const noexcept { return cardWarning_; }
  void OnInput(const core::InputEvent& event) noexcept;
  void Tick() noexcept;
  // Presses after a choice belong to the screen that it opens.
  std::optional<core::InputEvent> NextInput() noexcept { return input_.NextInput(); }
  void Sleep() noexcept;
  bool Sleeping() const noexcept { return sleep_ != SleepStage::kAwake; }
  bool Resting() const noexcept { return sleep_ == SleepStage::kAsleep; }
  bool Idle() const noexcept;
  bool WorkWaiting() const noexcept;
  // Once Done(), the desk is free and Chosen() holds the name of the book to
  // open, or nothing for Back or where the library found no books (Empty()).
  const core::InputEvent& LastInput() const noexcept { return last_; }
  bool Done() const noexcept { return done_; }
  std::optional<std::string_view> Chosen() const noexcept {
    return chosen_ ? std::optional<std::string_view>(name_) : std::nullopt;
  }
  // Whether the library ended on its note that it found no books, or no
  // card or folder to read.
  bool Empty() const noexcept { return empty_; }
  const Menu& List() const noexcept { return menu_.TheMenu(); }
  const MenuDrawer::Spots& Spots() const noexcept { return menu_.Spots(); }
  // How many times the library has listed the books folder since it entered.
  std::size_t Listings() const noexcept { return listings_; }

 private:
  // Draws the page that holds the mark if the list holds its books, and
  // otherwise begins listing them.
  void ShowMark() noexcept;
  void BeginListing(const BookShelf::Window& window) noexcept;
  void Listed(core::StorageStatus status) noexcept;
  // Reads what is known of the books on `page`, whose names the list holds, and
  // then has the page drawn.
  void BeginRows(const Menu::Page& page) noexcept;
  void RowsRead() noexcept;
  void SaveOpenBook() noexcept;
  void Draw() noexcept;
  void DrawEmpty() noexcept;
  void Take(const BookPress& press) noexcept;
  void PanelFailed() noexcept;

  Desk& desk_;
  BookShelf& shelf_;
  core::Clock& clock_;
  core::TraceStream& stream_;
  LibraryList list_;
  LibraryIndex index_;
  // The books on the page whose rows it has read, or is reading.
  std::size_t rowsFirst_ = 0;
  std::size_t rowsCount_ = 0;
  bool reading_ = false;
  MenuSession menu_{list_};
  BookInput input_;
  std::uint16_t margin_ = 0;
  core::StorageStatus status_ = core::StorageStatus::kOk;
  core::InputEvent last_{};
  // Whether a book was chosen, and its name, which has room for the longest
  // name from the start, so that the library allocates it only once.
  bool chosen_ = false;
  std::string name_;
  // A listing is under way, and whether it is the first since the library
  // entered, which places the mark; when it began, and how many there have
  // been.
  bool listing_ = false;
  bool entering_ = false;
  std::uint64_t listingSince_ = 0;
  std::size_t listings_ = 0;
  bool drawDue_ = false;
  bool showing_ = false;
  bool cardWarning_ = false;
  bool down_ = false;
  enum class SleepStage : std::uint8_t { kAwake, kRequested, kBand, kAsleep };
  SleepStage sleep_ = SleepStage::kAwake;
  bool done_ = false;
  bool empty_ = false;
};

}  // namespace bn::reader
