#pragma once

#include <cstdint>
#include <expected>

#include "epub/package.h"
#include "epub/zip.h"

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
// An entry is three numbers: the offset of its header in the ZIP file and the
// number of bytes it holds, in decimal, and the checksum of those bytes as
// eight hexadecimal digits. They identify the file as well as its name would,
// and the ZIP file's directory holds all three.
//
// These are the lines that `bn-epub info` prints, with entries in place of
// names. Two readings of a book that have the same checksum found the same
// things in its package.
//
// The package keeps no entry for a document of the spine, only where its
// record is in the directory, so whoever computes the checksum reads the
// entries, and may read a spine of thousands a few at a time: it calls
// Begin(), then Add() for each document of the spine in order, then Finish().
class PackageDigest {
 public:
  // Begins the lines of `package`, up to its documents.
  void Begin(const Package& package) noexcept;
  // The next document's line. `entry` is its entry, which counts only if the
  // document is `present`.
  void Add(const SpineItem& document, const ZipEntry& entry) noexcept;
  // The lines after the documents: returns the checksum of them all.
  std::uint32_t Finish(const Package& package) noexcept;

 private:
  std::uint32_t checksum_ = 0;
};

// Computes the whole checksum in one call, for a tool or a test. `archive` is
// the book's ZIP file, open, from which it reads the entry of each document
// that the book has. Returns what went wrong if it cannot read one.
std::expected<std::uint32_t, ZipStatus> PackageChecksum(const Package& package, ZipArchive& archive) noexcept;

}  // namespace bn::epub
