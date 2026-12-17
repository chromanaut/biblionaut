#pragma once

#include <cstddef>
#include <span>
#include <string_view>

#include "core/block_file.h"
#include "core/byte_source.h"
#include "epub/zip.h"

// The files of a book, reached by their paths.
//
// Code that reads a book's documents and the files they name uses this
// interface, and never sees that a book is a ZIP file: a test can supply
// files held in memory instead.

namespace bn::epub {

// A book's files, one open at a time.
//
// Opening a file takes steps, because a book decides how many files it has,
// and finding one among tens of thousands takes a long time: call
// BeginOpen(), then StepOpen() until it returns false. The book does not
// decide how long a step takes.
class BookFiles {
 public:
  // Begins opening the file at `path`: a path from the top of the book with
  // no '/' in front, as ResolveBookPath() returns it and as the ZIP file
  // names its entries, in any case of its ASCII letters (PathHash(),
  // epub/book_path.h). BeginOpen() ends the use of whatever file was open
  // before, and drops an opening that is still in progress. It reads nothing.
  // `path` must stay valid and unchanged until the opening ends.
  virtual void BeginOpen(std::string_view path) noexcept = 0;

  // Does the next step of the opening. Returns true if there is more to do.
  // Returns false once the opening has ended: `source` is then the file, to
  // be read from its start, or null if the book has no such file or the file
  // cannot be opened. With no opening in progress, StepOpen() returns false
  // and null.
  //
  // The source is valid until the next BeginOpen(). A damaged file ends in
  // the source's kError, at the latest when its last byte has been read, so
  // a file has been read whole only once the source has returned its end.
  [[nodiscard]] virtual bool StepOpen(core::ByteSource*& source) noexcept = 0;

  // Opens the file at `path` in one call: BeginOpen(), then StepOpen() until
  // it returns false. The book decides how long this takes, so code that
  // works in steps does not call it.
  [[nodiscard]] core::ByteSource* Open(std::string_view path) noexcept {
    core::ByteSource* source = nullptr;
    BeginOpen(path);
    while (StepOpen(source)) {
    }
    return source;
  }

 protected:
  ~BookFiles() = default;  // Never destroyed through the interface.
};

// The entries of a ZIP file as a book's files.
//
// ZipBookFiles finds each entry with ZipArchive::FindStep(), one call for
// each step of an opening. ZipArchive's header states the cost of the whole
// search: almost nothing for entries requested in the file's order, and a
// read of the whole directory for one that does not exist. The step that
// finds the entry also opens it (ZipEntryReader::Open()). So where the file
// is read 4 KB at a time and the path is no longer than kMaxBookPath, a step
// makes at most three reads of storage for the directory and two for the
// entry. ZipBookFiles reads through the ZipEntryReader that it receives, one
// entry at a time.
class ZipBookFiles final : public BookFiles {
 public:
  // `archive` must be open, and `entries` must be a BlockFile open on the
  // same ZIP file, for the entries' own bytes (ZipArchive explains why it
  // should not be the directory's). All three must stay alive for as long
  // as the ZipBookFiles is in use, and nothing else may use them while a
  // file is being read.
  ZipBookFiles(ZipArchive& archive, core::BlockFile& entries, ZipEntryReader& reader) noexcept
      : archive_(archive), entries_(entries), reader_(reader) {}

  void BeginOpen(std::string_view path) noexcept override;
  [[nodiscard]] bool StepOpen(core::ByteSource*& source) noexcept override;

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
  // DocumentSheets::Begin(): the package has the place of its record in the
  // directory (SpineItem::record), so no search of the directory for its name
  // is needed.
  [[nodiscard]] core::ByteSource* OpenAt(const ZipEntry& entry, std::span<char> path, std::size_t& length) noexcept;

  // How finding or opening the last requested file ended: kOk if it opened,
  // kNotFound if the book has no file of that name, or what went wrong.
  // kMore while an opening is in progress.
  ZipStatus Status() const noexcept { return status_; }

 private:
  ZipArchive& archive_;
  core::BlockFile& entries_;
  ZipEntryReader& reader_;
  ZipStatus status_ = ZipStatus::kNotOpen;
  // The opening in progress: the path, and how far the search for it has gone.
  std::string_view path_;
  ZipArchive::Search search_;
  bool opening_ = false;
};

}  // namespace bn::epub
