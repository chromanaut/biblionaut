#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>

#include "layout/chapter_lines.h"
#include "reader/book_note.h"

namespace bn::reader {

// The last completed book refresh. A prepared page and even a page being
// written to the panel have no effect here. See docs/displayed-page.md.
class DisplayedPage final {
 public:
  void Record(std::size_t book, std::size_t chapter, const layout::ChapterPage* page, BookNote note,
              const NoteReason& reason, std::optional<std::size_t> entry) noexcept;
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
    return state_ != State::kNone && book_ == book && chapter_ == chapter;
  }
  bool HasText() const noexcept { return state_ == State::kCurrent && note_ == BookNote::kNone; }

  std::size_t Chapter() const noexcept { return chapter_; }
  const layout::ChapterPage& Page() const noexcept { return page_; }
  BookNote Note() const noexcept { return note_; }
  const NoteReason& Reason() const noexcept { return reason_; }
  std::optional<std::size_t> Entry() const noexcept { return entry_; }

 private:
  enum class State : std::uint8_t { kNone, kCurrent, kPreviousBook };
  State state_ = State::kNone;
  bool covered_ = false;
  BookNote note_ = BookNote::kNone;
  NoteReason reason_;
  std::size_t book_ = 0;
  std::size_t chapter_ = 0;
  layout::ChapterPage page_;
  std::optional<std::size_t> entry_;
};

}  // namespace bn::reader
