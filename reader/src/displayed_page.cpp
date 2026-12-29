#include "reader/displayed_page.h"

namespace bn::reader {

void DisplayedPage::OpeningBook() noexcept {
  entry_.reset();
  progress_ = {};
  if (state_ == State::kCurrent) {
    state_ = State::kPreviousBook;
  }
}

void DisplayedPage::Record(std::size_t book, const BookPage& page, std::optional<std::size_t> entry,
                           const BookProgress::Page& progress) noexcept {
  state_ = page.Exists() ? State::kCurrent : State::kNone;
  covered_ = false;
  book_ = book;
  page_ = page;
  entry_ = HasText() ? entry : std::nullopt;
  progress_ = HasText() ? progress : BookProgress::Page{};
}

}  // namespace bn::reader
