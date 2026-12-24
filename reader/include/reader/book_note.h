#pragma once

#include <cstdint>

#include "epub/import_reason.h"
#include "reader/shelf_importer.h"

namespace bn::reader {

// Which note a page is, if it is a note, and so what the note states.
enum class BookNote : std::uint8_t {
  kNone,             // A page of the chapter's text.
  kRefused,          // The importer could import none of the chapter.
  kCutShort,         // The importer could not import the rest of the chapter, after the page before.
  kNotImported,      // The chapter is not imported, and the viewer could not import it now.
  kBookNotImported,  // The book has no bundle that the viewer can use, and it could not make one now.
  kBookNotOpened,    // The viewer cannot open the book, or show its page (NotOpened).
};

// Why the viewer cannot open a book, or show the page where the book was,
// other than for lack of a bundle (ShelfImporter::NotImported).
enum class NotOpened : std::uint8_t {
  kNotABook,       // Its file, named as an EPUB, is not a ZIP file.
  kNameTooLong,    // Its file's name makes a path longer than the card's file system accepts.
  kUnreadable,     // The viewer could not read its file, or open its bundle.
  kNotPrepared,    // The importer made its bundle, and the viewer still cannot open it.
  kNothingToShow,  // No chapter of it has anything to show.
  kPageNotSet,     // The finder could not lay out again the page where the book was.
  kPageNotRead,    // The card failed to read the page where the book was, which the finder was laying out again.
};

// Why the viewer shows a note. A note states the one of these that is of its
// kind, and leaves the others as they are here.
struct NoteReason {
  epub::ImportReason chapter = epub::ImportReason::kNone;  // kRefused and kCutShort: as the chapter's record has it.
  ShelfImporter::NotImported notImported = ShelfImporter::NotImported::kFailed;  // kNotImported and kBookNotImported.
  NotOpened notOpened = NotOpened::kUnreadable;                                  // kBookNotOpened.
};

}  // namespace bn::reader
