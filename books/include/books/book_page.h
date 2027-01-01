#pragma once

#include <cstddef>

#include "books/book_note.h"
#include "layout/chapter_lines.h"

namespace bn::reader {

// A page of a book that the viewer shows or prepares: a page of a chapter's
// text, or a note in its place. OfText(), OfNote(), and None() each make a
// complete page, and nothing changes a page later. See docs/displayed-page.md.
class BookPage final {
 public:
  BookPage() noexcept = default;

  // Returns the page of `chapter`'s text that the pager laid out as `layout`.
  static BookPage OfText(std::size_t chapter, const layout::ChapterPage& layout) noexcept;
  // Returns a page with a note about `chapter`, at the place `at` in it: the
  // start, or the end after a chapter that was cut short. `reason` is why the
  // viewer shows the note.
  static BookPage OfNote(std::size_t chapter, BookNote note, const NoteReason& reason,
                         layout::ChapterPlace at = {}) noexcept;
  // Returns no page: the viewer is opening a book or, with `note`, cannot show
  // it, for `reason`. `chapter` is the chapter of the previous page. The viewer
  // compares it with the chapter on the panel to choose the kind of refresh.
  static BookPage None(std::size_t chapter, BookNote note = BookNote::kNone, const NoteReason& reason = {}) noexcept;

  // Returns whether this is a page of the book: text, or a note about a
  // chapter. The reader can turn from it to the pages around it.
  bool Exists() const noexcept { return layout_.found; }
  // Returns whether this is a page of a chapter's text.
  bool HasText() const noexcept { return Exists() && note_ == BookNote::kNone; }
  // Returns whether both pages are text of the same chapter and begin and end
  // at the same places.
  bool SameText(const BookPage& other) const noexcept;

  std::size_t Chapter() const noexcept { return chapter_; }
  BookNote Note() const noexcept { return note_; }
  const NoteReason& Reason() const noexcept { return reason_; }
  const layout::ChapterPage& Layout() const noexcept { return layout_; }
  // The places of the first line, and of the line after the last.
  const layout::ChapterPlace& First() const noexcept { return layout_.first; }
  const layout::ChapterPlace& Next() const noexcept { return layout_.next; }

 private:
  std::size_t chapter_ = 0;
  BookNote note_ = BookNote::kNone;
  NoteReason reason_;
  layout::ChapterPage layout_;  // `found` is whether the page exists.
};

}  // namespace bn::reader
