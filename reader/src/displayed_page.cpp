#include "reader/displayed_page.h"

namespace bn::reader {

void DisplayedPage::OpeningBook() noexcept {
  entry_.reset();
  progress_ = {};
  if (state_ == State::kCurrent) {
    state_ = State::kPreviousBook;
  }
}

void DisplayedPage::Record(std::size_t book, std::size_t chapter, const layout::ChapterPage* page, BookNote note,
                           const NoteReason& reason, std::optional<std::size_t> entry,
                           BookProgress::Page progress) noexcept {
  state_ = page != nullptr ? State::kCurrent : State::kNone;
  covered_ = false;
  book_ = book;
  chapter_ = chapter;
  if (page != nullptr) {
    page_ = *page;
  }
  note_ = note;
  reason_ = reason;
  entry_ = HasText() ? entry : std::nullopt;
  progress_ = HasText() ? progress : BookProgress::Page{};
}

}  // namespace bn::reader
