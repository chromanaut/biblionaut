#include "books/book_tour.h"

#include "core/log_line.h"

namespace bn::reader {

void BookTour::MoveOn() noexcept {
  if (!Running()) {
    return;
  }
  // The first call in a book is for its first page.
  ++steps_;
  if (steps_ < kForward) {
    asks_ = Asked::kNextPage;
  } else if (steps_ < kForward + kBack) {
    asks_ = Asked::kPreviousPage;
  } else {
    steps_ = 0;
    asks_ = Asked::kBook;
  }
}

void BookTour::End(core::StorageStatus listed, core::TraceStream& stream) noexcept {
  done_ = true;
  if (listed == core::StorageStatus::kOk) {
    stream.SendText("book: the tour is done.");
    return;
  }
  core::LogLine line;
  line.Text("book: the tour stopped: cannot list the books (").Text(core::StorageStatusName(listed)).Text(")");
  stream.SendText(line.View());
}

}  // namespace bn::reader
