#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>

#include "books/book_page.h"
#include "books/book_progress.h"

namespace bn::reader {

// The page of the book that the panel shows or that a menu covers, as of the
// last finished refresh. The viewer calls Record() when the panel has finished
// showing a page, so a page that it prepares changes nothing here. See
// docs/displayed-page.md.
class DisplayedPage final {
 public:
  // Records a page that the panel has finished showing, its entry in the table
  // of contents, and its progress. Drops the entry and the progress of a note.
  void Record(std::size_t book, const BookPage& page, std::optional<std::size_t> entry,
              const BookProgress::Page& progress = {}) noexcept;
  // Call this when the viewer opens a book, even the same one: CanReturn() then
  // returns false until the next page. SameChapter() still uses the old page,
  // for the choice of the refresh.
  void OpeningBook() noexcept;
  // Forgets everything. Call this before the viewer tries the card again.
  void ForgetCard() noexcept { *this = {}; }

  // Records that a menu or a notice covers the page. The viewer can still
  // return to the page. Record() ends this, and so does ForgetCard().
  void Cover() noexcept { covered_ = true; }
  bool Covered() const noexcept { return covered_; }
  bool Visible() const noexcept { return state_ != State::kNone && !covered_; }
  // Returns whether the viewer can go back to the recorded page of `book`.
  bool CanReturn(std::size_t book) const noexcept { return state_ == State::kCurrent && book_ == book; }
  // Returns whether the last recorded page is in this chapter, even if the
  // viewer has opened the book again since.
  bool SameChapter(std::size_t book, std::size_t chapter) const noexcept {
    return state_ != State::kNone && book_ == book && page_.Chapter() == chapter;
  }
  bool HasText() const noexcept { return state_ == State::kCurrent && page_.HasText(); }
  // Returns whether the panel shows a page of this book's text that nothing
  // covers.
  bool ShowsText(std::size_t book) const noexcept { return HasText() && !covered_ && book_ == book; }

  const BookPage& Page() const noexcept { return page_; }
  std::optional<std::size_t> Entry() const noexcept { return entry_; }
  // How much of the book the reader has read at the end of the page, if the
  // viewer knew it when it drew the page.
  std::optional<BookProgress::Share> Share() const noexcept { return progress_.share; }
  const BookProgress::Page& Progress() const noexcept { return progress_; }

 private:
  enum class State : std::uint8_t { kNone, kCurrent, kPreviousBook };
  State state_ = State::kNone;
  bool covered_ = false;
  std::size_t book_ = 0;
  BookPage page_;
  std::optional<std::size_t> entry_;
  BookProgress::Page progress_;
};

}  // namespace bn::reader
