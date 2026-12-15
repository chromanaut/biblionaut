#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

// Finds a file of a book from the way that another file of the book refers
// to it.

namespace bn::epub {

// The longest path that a file in a book may have and still be found.
// Longer paths can exist, but no book yet seen has one of 100 bytes.
inline constexpr std::size_t kMaxBookPath = 512;

// Resolves which file of the book `reference` means: an `href` or `src` as
// written in a document of the book, such as "../images/a%20b.jpg#top".
// `base` is the directory that holds that document, as a path from the top
// of the book ending in '/', or empty for the top itself.
//
// ResolveBookPath() writes the result to `path` as the ZIP file names the
// file: from the top of the book, with no '/' in front. To get there, it
// drops whatever follows a '#' or a '?', decodes each %XX into the byte it
// stands for, starts again from the top for a reference that begins with
// '/', and resolves every "." and ".." (a ".." that would climb out of the
// book stays at the top).
//
// Returns the path's length, or 0 if the reference does not name a file of
// the book: it is empty, it points elsewhere ("https://..."), or the path
// would be longer than `path` has room for.
std::size_t ResolveBookPath(std::string_view base, std::string_view reference, std::span<char> path) noexcept;

// Writes to `fragment` the place within a file that `reference` means: what
// follows its '#', with each %XX decoded into the byte it stands for ("top"
// for "a.xhtml#top"). It is the id of an element of that file.
//
// Returns its length, or 0 if the reference names no place, or names one
// longer than `fragment` has room for.
std::size_t ReferenceFragment(std::string_view reference, std::span<char> fragment) noexcept;

// The directory that holds a file of the book, in the form that
// ResolveBookPath() expects for its `base`: "OEBPS/text/" for
// "OEBPS/text/ch1.xhtml", and an empty string for a file at the top.
std::string_view BookDirectory(std::string_view path) noexcept;

// A number that stands for a name, such as an id: the same for the same
// bytes, and in practice different for different bytes. NameHash() keeps 48
// bits, so among the few thousand names that a book can have, the chance
// that two share a number is about one in a hundred million.
std::uint64_t NameHash(std::string_view name) noexcept;

// A number that stands for a path of the book: NameHash() of the path with
// each ASCII capital letter read as its small letter.
//
// A path names a file of the book whose name in the ZIP file is the same
// but for the case of ASCII letters, as ZipArchive::Find() matches names. A
// book made on a computer whose file system ignores case can refer to a
// file in another case than its ZIP file names it, and the book still works
// there. The EPUB standard forbids two names in one folder that differ only
// in case, so in a book that keeps to it, no path can name two files. Other
// letters must be in the same case: "Ä" does not name "ä".
std::uint64_t PathHash(std::string_view path) noexcept;

}  // namespace bn::epub
