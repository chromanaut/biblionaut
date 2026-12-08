#pragma once

#include <cstddef>
#include <string>
#include <string_view>

namespace bn::reader {

// The places on the card where the EPUB that a bundle was built from may
// be, found from the bundle's name, as the import check names a bundle
// after its book (reader/import_check.h). A bundle `NAME.bundle`, or
// `NAME`, may belong to `NAME.epub` beside it; to `/books/NAME.epub`; or,
// for a NAME of the form `A-B`, to `/books/A/B.epub`, which is how the
// import check names the bundle of a book one folder down; and to the same
// names from the top of the card, where the import check looks when
// `/books` has no book.
//
// The caller finds which of them is the bundle's EPUB: the first whose
// length is the one the bundle records for its EPUB, and whose ZIP
// directory has the checksum the bundle records (epub::ZipDirectorySum).
// The search ignores when the EPUB was last written, since a bundle built
// on a computer records the computer's time for its EPUB, which a card's
// file system stores in another form.
//
// Puts the next of those paths, from the one numbered `at`, into `path`,
// moves `at` past it, and returns true; or returns false, with `path`
// empty, once there are no more. Begin with `at` 0. Skips a name that is
// not a path the storage accepts, and a name already considered.
bool NextEpubPath(std::string_view bundlePath, std::size_t& at, std::string& path) noexcept;

}  // namespace bn::reader
