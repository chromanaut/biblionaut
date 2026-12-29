#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>

#include "reader/book_page.h"
#include "reader/book_progress.h"

namespace bn::reader {

// The last completed book refresh. A prepared page and even a page being
// written to the panel have no effect here. See docs/displayed-page.md.
class DisplayedPage final {
 public:
  void Record(std::size_t book, const BookPage& page, std::optional<std::size_t> entry,
              const BookProgress::Page& progress = {}) noexcept;
  // Opening even the same book starts a new route. The old chapter can
  // still tell the panel which kind of refresh to use.
  void OpeningBook() noexcept;
  void ForgetCard() noexcept { *this = {}; }

  // A menu or a temporary import notice hides the page without changing
  // where a reversal should lead. Only a completed refresh uncovers it.
  void Cover() noexcept { covered_ = true; }
  bool Covered() const noexcept { return covered_; }
  bool Visible() const noexcept { return state_ != State::kNone && !covered_; }
  bool CanReturn(std::size_t book) const noexcept { return state_ == State::kCurrent && book_ == book; }
  bool SameChapter(std::size_t book, std::size_t chapter) const noexcept {
    return state_ != State::kNone && book_ == book && page_.Chapter() == chapter;
  }
  bool HasText() const noexcept { return state_ == State::kCurrent && page_.HasText(); }
  // Whether the panel shows a page of the book's text, with nothing over it.
  bool ShowsText(std::size_t book) const noexcept { return HasText() && !covered_ && book_ == book; }

  const BookPage& Page() const noexcept { return page_; }
  std::optional<std::size_t> Entry() const noexcept { return entry_; }
  // How much of the book ends with the page, if the viewer knew as it drew it.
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
