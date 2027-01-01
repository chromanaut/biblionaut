#pragma once

#include <cstddef>
#include <string>
#include <string_view>

#include "books/book_note.h"

namespace bn::reader {

// The words of a note that the book viewer shows in place of a page
// (docs/book-notes.md). Write them for someone who does not know how the
// firmware works, and say what the reader can do about the problem. `text`
// points to a string literal, so it stays valid.
struct NoteWords {
  std::string title;
  std::string_view text;
};

// Returns the words of `note`, which the viewer shows for `reason`, or empty
// words for BookNote::kNone. The title of a chapter's note gives the number of
// `chapter`, which counts from 0, and how many `chapters` the book has. The
// title of a book's note gives the name of its file, `file`.
NoteWords WordsOf(BookNote note, const NoteReason& reason, std::size_t chapter, std::size_t chapters,
                  std::string_view file);

// Return the words of the note that the viewer shows while the importer makes a
// book's bundle, or imports a chapter. `title` is the title in the EPUB, or
// empty until the importer has read it.
NoteWords PreparingBook(std::string_view title);
NoteWords PreparingChapter(std::size_t chapter, std::size_t chapters);

}  // namespace bn::reader
