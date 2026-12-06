#pragma once

#include <cstddef>
#include <string>
#include <string_view>

namespace bn::reader {

// Where on the card the EPUB a bundle was made of may be, by the bundle's
// name, as the import check names a bundle after its book
// (reader/import_check.h): a bundle `NAME.bundle`, or `NAME`, is of
// `NAME.epub` beside it; or of `/books/NAME.epub`, or of `/books/A/B.epub`
// for a NAME that is `A-B`, which is what a book one folder down has its
// bundle called; and the same from the top of the card, which the import
// check looks in when `/books` has no book.
//
// Which of them is the bundle's EPUB is the caller's to find: the first
// that is as long as the bundle says its EPUB is, and whose ZIP directory
// has the checksum the bundle says (epub::ZipDirectorySum). When it was
// last written is not looked at, since a bundle made on a computer has the
// computer's time for its EPUB, which a card's file system keeps in
// another form.
//
// Puts the next of those paths, from the one numbered `at`, into `path`,
// moves `at` past it, and says true; or says false, `path` empty, once
// there are no more. Begin with `at` 0. A name that is no path storage
// takes is passed over, and so is one looked at already.
bool NextEpubPath(std::string_view bundlePath, std::size_t& at, std::string& path) noexcept;

}  // namespace bn::reader
