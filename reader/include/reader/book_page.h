#pragma once

#include <cstddef>

#include "layout/chapter_lines.h"
#include "reader/book_note.h"

namespace bn::reader {

// The page of a book that the viewer shows or prepares: a page of a chapter's
// text, or a note in its place. A page is made whole, by one of the functions
// below, so that nothing of the page before is left in it. See
// docs/displayed-page.md.
class BookPage final {
 public:
  BookPage() noexcept = default;

  // The page of `chapter`'s text that the pager laid out as `layout`.
  static BookPage OfText(std::size_t chapter, const layout::ChapterPage& layout) noexcept;
  // The note `note` about `chapter`, which stands at `at` in it, for `reason`.
  static BookPage OfNote(std::size_t chapter, BookNote note, const NoteReason& reason,
                         layout::ChapterPlace at = {}) noexcept;
  // No page: the book is being opened, or, with `note`, cannot be shown, for
  // `reason`. `chapter` is the chapter of the page before. The viewer compares
  // it with the chapter on the panel to choose the refresh that shows the note.
  static BookPage None(std::size_t chapter, BookNote note = BookNote::kNone, const NoteReason& reason = {}) noexcept;

  // Whether there is a page of the book: text, or a note about a chapter. The
  // buttons go from it to the pages around it.
  bool Exists() const noexcept { return layout_.found; }
  // Whether it is a page of a chapter's text.
  bool HasText() const noexcept { return Exists() && note_ == BookNote::kNone; }
  // Whether both are the same lines of the same chapter's text.
  bool SameText(const BookPage& other) const noexcept;

  std::size_t Chapter() const noexcept { return chapter_; }
  BookNote Note() const noexcept { return note_; }
  const NoteReason& Reason() const noexcept { return reason_; }
  const layout::ChapterPage& Layout() const noexcept { return layout_; }
  // The place of its first line, and of the line after its last.
  const layout::ChapterPlace& First() const noexcept { return layout_.first; }
  const layout::ChapterPlace& Next() const noexcept { return layout_.next; }

 private:
  std::size_t chapter_ = 0;
  BookNote note_ = BookNote::kNone;
  NoteReason reason_;
  layout::ChapterPage layout_;  // Its `found` is whether the page exists.
};

}  // namespace bn::reader
