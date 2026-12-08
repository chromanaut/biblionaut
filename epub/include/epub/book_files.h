#pragma once

#include <cstddef>
#include <span>
#include <string_view>

#include "core/block_file.h"
#include "core/byte_source.h"
#include "epub/zip.h"

// The files of a book, reached by their paths.
//
// Code that reads a book's documents and the files they name goes through
// this interface, and never sees that a book is a ZIP file: a test can give
// it files held in memory.

namespace bn::epub {

// A book's files, one open at a time.
class BookFiles {
 public:
  // Opens the file at `path`, to be read from its start: a path from the
  // top of the book with no '/' in front, as ResolveBookPath() returns it
  // and as the ZIP file names its entries. Open() ends the use of whatever
  // file was open before. Returns null if the book has no such file, or if
  // the file cannot be opened.
  //
  // The source is valid until the next Open(). A damaged file ends in the
  // source's kError, at the latest when its last byte has been read, so a
  // file has been read whole only once the source has returned its end.
  [[nodiscard]] virtual core::ByteSource* Open(std::string_view path) noexcept = 0;

 protected:
  ~BookFiles() = default;  // Never destroyed through the interface.
};

// The entries of a ZIP file as a book's files.
//
// ZipBookFiles finds each entry with ZipArchive::Find(), whose header states
// the cost: almost nothing for entries requested in the file's order, and a
// read of the whole directory for one that does not exist. It reads through
// the ZipEntryReader that it receives, one entry at a time.
class ZipBookFiles final : public BookFiles {
 public:
  // `archive` must be open, and `entries` must be a BlockFile open on the
  // same ZIP file, for the entries' own bytes (ZipArchive explains why it
  // should not be the directory's). All three must stay alive for as long
  // as the ZipBookFiles is in use, and nothing else may use them while a
  // file is being read.
  ZipBookFiles(ZipArchive& archive, core::BlockFile& entries, ZipEntryReader& reader) noexcept
      : archive_(archive), entries_(entries), reader_(reader) {}

  [[nodiscard]] core::ByteSource* Open(std::string_view path) noexcept override;

  // Opens the file whose place in the ZIP file the caller already has, from
  // the directory or from a book's package, without finding the file by its
  // name. OpenAt() reads the file's path from the entry's own header into
  // `path`: this leads back from a place to the name that the file's links
  // are relative to. `length` is how much of `path` the name fills.
  //
  // Returns null if the entry cannot be opened, if its path cannot be read,
  // or if the path is longer than `path` has room for (kUnsupported). Even
  // then, `path` holds as much of the path as fits, to identify the file,
  // or none of it if the path could not be read.
  //
  // Code opens a document of a book's spine this way to pass it to
  // DocumentSheets::Begin(): the package has its place (SpineItem::entry),
  // so no search of the directory for its name is needed.
  [[nodiscard]] core::ByteSource* OpenAt(const ZipEntry& entry, std::span<char> path, std::size_t& length) noexcept;

  // How finding or opening the last requested file ended: kOk if it opened,
  // kNotFound if the book has no file of that name, or what went wrong.
  ZipStatus Status() const noexcept { return status_; }

 private:
  ZipArchive& archive_;
  core::BlockFile& entries_;
  ZipEntryReader& reader_;
  ZipStatus status_ = ZipStatus::kNotOpen;
};

}  // namespace bn::epub
