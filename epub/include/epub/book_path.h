#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

// These functions resolve a link or an address in a book's document to the path
// of the file that it names. They also hash paths and ids, so that other code
// can compare them without keeping their text.

namespace bn::epub {

// The longest path, in bytes, with which the firmware can find a file in a
// book.
inline constexpr std::size_t kMaxBookPath = 512;

// Resolves `reference`, an `href` or `src` as written in a document of the
// book, such as "../images/a%20b.jpg#top", to the path of a file in the book.
// `base` is the directory of that document (BookDirectory()).
//
// Writes the path to `path` in the form that the ZIP file uses: from the top of
// the book, without a '/' at the start. ResolveBookPath() ignores everything
// from the first '#' or '?', decodes each %XX, and resolves "." and "..". A
// ".." at the top of the book has no effect. A reference that begins with '/'
// starts from the top of the book.
//
// Returns the path's length. Returns 0 if the reference names no file of the
// book, because it is empty or points outside the book ("https://..."), or if
// the path does not fit in `path`. Also returns 0 if a name that contains a '%'
// is longer than 256 bytes after decoding.
std::size_t ResolveBookPath(std::string_view base, std::string_view reference, std::span<char> path) noexcept;

// Writes to `fragment` the id of the element that `reference` points to: the
// text after the first '#', with each %XX decoded ("top" for "a.xhtml#top").
// Returns its length, or 0 if the reference has no id, or if the id does not
// fit in `fragment`.
std::size_t ReferenceFragment(std::string_view reference, std::span<char> fragment) noexcept;

// Returns the directory of a file of the book, in the form that
// ResolveBookPath() needs for `base`: "OEBPS/text/" for
// "OEBPS/text/ch1.xhtml", and an empty string for a file at the top.
std::string_view BookDirectory(std::string_view path) noexcept;

// Returns a 48-bit hash of a name, such as an id. Callers compare only the
// hashes: among a few thousand names, the chance that two have the same hash is
// about one in a hundred million.
std::uint64_t NameHash(std::string_view name) noexcept;

// Returns a hash of a path in the book that ignores the case of ASCII letters:
// NameHash() of the path in lowercase. Other letters must have the same case:
// "Ä" does not match "ä".
//
// Some books come from a file system that ignores case, and refer to a file in
// another case than the ZIP file does. ZipArchive::Find() therefore ignores the
// case of ASCII letters too. The EPUB standard forbids two names in
// one folder that differ only in case, so a path in a valid book still names
// only one file.
std::uint64_t PathHash(std::string_view path) noexcept;

}  // namespace bn::epub
