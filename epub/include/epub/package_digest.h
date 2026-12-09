#pragma once

#include <cstdint>

#include "epub/package.h"

// For comparing Package with itself elsewhere (on a device with the
// desktop), or with another reading of the package altogether.

namespace bn::epub {

// Reduces everything that `package` holds about the book it last read to a
// checksum: the CRC-32 of these lines, each with its line end.
//
//   title: A Tale of Two Cities      the title, the author and the language,
//   author: Charles Dickens          or "-" for one that the book lacks
//   language: en
//   package: OEBPS/content.opf       the path of the package file
//   manifest: 44                     how many files the manifest lists
//   cover: jpeg 1024 30000 9a0b1c2d  its kind and its entry, or "cover: -"
//   nav: 2048 512 00c0ffee           its entry, or "nav: -"
//   ncx: 4096 900 1234abcd           its entry, or "ncx: -"
//   spine: 40                        how many documents, then a line for each:
//   + xhtml 8192 6000 89abcdef       '+' if it is in the book's main flow and
//   - xhtml ?                        '-' if it is set aside, its kind, and its
//                                    entry, or '?' if it is not in the book
//   unknown: 0                       documents that the spine names and the
//                                    manifest does not list
//   cut short: 0                     1 if the parser found an error in the
//                                    package file after its spine
//
// PackageChecksum() writes an entry as three numbers: the offset of its
// header in the ZIP file and the number of bytes it holds, in decimal, and
// the checksum of those bytes as eight hexadecimal digits. They identify
// the file as well as its name would, and getting them costs no read of the
// ZIP file.
//
// These are the lines that `bn-epub info` prints, with entries in place of
// names. Two readings of a book that have the same checksum found the same
// things in its package.
std::uint32_t PackageChecksum(const Package& package) noexcept;

}  // namespace bn::epub
