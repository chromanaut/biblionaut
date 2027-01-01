#pragma once

#include <cstdint>

#include "books/shelf_importer.h"
#include "epub/import_reason.h"

namespace bn::reader {

// The kind of note that the viewer shows in place of a page of the book
// (docs/book-notes.md).
enum class BookNote : std::uint8_t {
  kNone,             // A page of the chapter's text.
  kRefused,          // The importer could import none of the chapter.
  kCutShort,         // The importer could not import the rest of the chapter. The note follows its last page.
  kNotImported,      // The chapter is not imported, and the viewer could not import it now.
  kBookNotImported,  // The book has no usable bundle, and the viewer could not make one now.
  kBookNotOpened,    // The viewer cannot open the book, or show its page (NotOpened).
};

// The reason that the viewer cannot open a book or show its page. If the viewer
// could not make the book's bundle, the reason is a ShelfImporter::NotImported
// instead.
enum class NotOpened : std::uint8_t {
  kNotABook,       // The file has the name of an EPUB, but is not a ZIP file.
  kNameTooLong,    // The file's path is longer than the card's file system accepts.
  kUnreadable,     // The viewer could not read the card, or open the bundle.
  kNotPrepared,    // The importer made the bundle, but the viewer cannot open it.
  kNothingToShow,  // No chapter has anything to show.
  kPageNotSet,     // The page finder could not lay out the page shown again.
  kPageNotRead,    // The card failed to read the page that the viewer has to draw.
};

// The reason for a note. The comments state which notes use each member.
struct NoteReason {
  epub::ImportReason chapter = epub::ImportReason::kNone;  // kRefused and kCutShort, from the chapter's record.
  ShelfImporter::NotImported notImported = ShelfImporter::NotImported::kFailed;  // kNotImported and kBookNotImported.
  NotOpened notOpened = NotOpened::kUnreadable;                                  // kBookNotOpened.
};

}  // namespace bn::reader
