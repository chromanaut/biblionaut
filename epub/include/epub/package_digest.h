#pragma once

#include <cstdint>
#include <expected>

#include "epub/package.h"
#include "epub/zip.h"

namespace bn::epub {

// Computes a checksum of what a Package holds about a book, to compare a
// device's result with the desktop's. The checksum is the CRC-32 of these
// lines, each with its line end:
//
//   title: A Tale of Two Cities      or "-" if the book has none
//   author: Charles Dickens          the same
//   language: en                     the same
//   package: OEBPS/content.opf       the path of the package file
//   manifest: 44                     Package::ManifestItems()
//   cover: jpeg 1024 30000 9a0b1c2d  its kind and its entry, or "-"
//   nav: 2048 512 00c0ffee           its entry, or "-"
//   ncx: 4096 900 1234abcd           its entry, or "-"
//   spine: 40                        the number of documents, and then for each:
//   + xhtml 8192 6000 89abcdef       '+' if linear, its kind, and its entry
//   - xhtml ?                        '-' if not linear, '?' if not present
//   unknown: 0                       Package::UnknownSpineItems()
//   cut short: 0                     1 if Package::CutShort()
//
// An entry is the offset of its header in the ZIP file, its uncompressed size,
// and its CRC-32 in hexadecimal. `bn-epub info` prints similar lines, with
// paths instead of entries.
//
// Call Begin(), then Add() for each document of the spine in order, and then
// Finish().
class PackageDigest {
 public:
  // Adds the lines before the documents.
  void Begin(const Package& package) noexcept;
  // Adds the line of the next document. Ignores `entry` if the document is not
  // `present`.
  void Add(const SpineItem& document, const ZipEntry& entry) noexcept;
  // Adds the lines after the documents, and returns the checksum.
  std::uint32_t Finish(const Package& package) noexcept;

 private:
  std::uint32_t checksum_ = 0;
};

// Computes the checksum in one call, for a tool or a test. Reads the entry of
// each document from `archive`, which must have the book open. Returns the
// error if it cannot read an entry.
std::expected<std::uint32_t, ZipStatus> PackageChecksum(const Package& package, ZipArchive& archive) noexcept;

}  // namespace bn::epub
