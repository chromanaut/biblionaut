#pragma once

#include <cstdint>

namespace bn::reader {

// Which note a page is, if it is a note, and so what the note states.
enum class BookNote : std::uint8_t {
  kNone,             // A page of the chapter's text.
  kRefused,          // The importer could import none of the chapter.
  kCutShort,         // The importer could not import the rest of the chapter, after the page before.
  kNotImported,      // The chapter is not imported, and the viewer could not import it now.
  kBookNotImported,  // The book has no bundle that the viewer can use, and it could not make one now.
  kBookNotOpened,    // The viewer cannot open the book, or show its page (BookViewer::NotOpened holds the reason).
};

}  // namespace bn::reader
