#pragma once

#include <cstddef>
#include <string>
#include <string_view>

#include "reader/book_note.h"

namespace bn::reader {

// The words of the notes that the book viewer shows in place of a page
// (docs/book-notes.md). They are for someone who does not know how a book is
// imported: a note calls importing "preparing", and states what the person
// reading can do where there is something to do. The text is a constant of the
// program, so the view of it stays valid.
struct NoteWords {
  std::string title;
  std::string_view text;
};

// The words of the note `note`, which the viewer shows for `reason`; none for
// BookNote::kNone. The title of a chapter's note names chapter `chapter` of the
// `chapters` that the book has, the first of them 0. The title of a note about
// the whole book names the book by its file, `file`.
NoteWords WordsOf(BookNote note, const NoteReason& reason, std::size_t chapter, std::size_t chapters,
                  std::string_view file);

// The words of the note that the viewer shows while the importer makes a book's
// bundle, or imports a chapter. `title` is the book's own title, or empty while
// the importer has not read it yet.
NoteWords PreparingBook(std::string_view title);
NoteWords PreparingChapter(std::size_t chapter, std::size_t chapters);

}  // namespace bn::reader
