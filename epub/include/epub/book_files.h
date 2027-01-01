#pragma once

#include <cstddef>
#include <span>
#include <string_view>
#include <variant>

#include "core/block_file.h"
#include "core/byte_source.h"
#include "epub/zip.h"

// Access to a book's files by their paths. Code that reads a book's documents
// uses the interface BookFiles, so that a test can supply files from memory
// instead of from a ZIP file.

namespace bn::epub {

// A book's files, with one open at a time.
//
// Opening a file takes steps, because a search among the tens of thousands of
// files that a book can have takes a long time. Call BeginOpen(), and then
// StepOpen() until it returns false. Each step does a bounded amount of work.
class BookFiles {
 public:
  // Begins to open the file at `path`, which is relative to the top of the
  // book, without a leading '/', as ResolveBookPath() returns it. The case of
  // ASCII letters does not matter (PathHash(), epub/book_path.h). BeginOpen()
  // closes the file that was open, or stops an opening that has not ended. It
  // reads nothing. `path` must stay valid until the opening ends.
  virtual void BeginOpen(std::string_view path) noexcept = 0;

  // Does the next step of the opening, and returns whether there is more to do.
  // When it returns false, `source` is the file at its start, or null if the
  // book does not have the file or it cannot be opened. If no opening is in
  // progress, StepOpen() returns false, and `source` is null.
  //
  // The source is valid until the next BeginOpen(). If the file is damaged, the
  // source returns kError, possibly only after its last byte. So the caller
  // knows that a file is sound only after the source has returned its end.
  [[nodiscard]] virtual bool StepOpen(core::ByteSource*& source) noexcept = 0;

  // Opens the file at `path` in one call, which can take a long time. Code that
  // works in steps must call BeginOpen() and StepOpen() instead.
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

// The entries of a ZIP file as a book's files. It reads them through the
// ZipEntryReader that the caller provides.
//
// Each StepOpen() searches part of the directory with ZipArchive::FindStep()
// or opens the matching entry with ZipEntryReader::Open(). With 4 KB blocks
// and a path no longer than kMaxBookPath, a search step reads storage at
// most three times and the opening step at most twice. See docs/document-sheets.md.
class ZipBookFiles final : public BookFiles {
 public:
  // `archive` must be open. `entries` must be open on the same ZIP file, and
  // should not be the BlockFile that `archive` reads through (docs/zip.md). All
  // three must outlast this object, and nothing else may use them while the
  // caller reads a file.
  ZipBookFiles(ZipArchive& archive, core::BlockFile& entries, ZipEntryReader& reader) noexcept
      : archive_(archive), entries_(entries), reader_(reader) {}

  void BeginOpen(std::string_view path) noexcept override;
  [[nodiscard]] bool StepOpen(core::ByteSource*& source) noexcept override;

  // Cancels any pending search or open.
  // Opens the file of `entry`, which the caller has from the directory, the
  // book's package, or its bundle, without a search for its name. The importer
  // opens a chapter's document this way.
  //
  // OpenAt() also reads the file's path, which the links in the file are
  // relative to, from the entry's own header. It writes as much of the path as
  // fits into `path`, and the number of characters written into `length` (0 if
  // it cannot read the path). It returns null if it cannot open the entry or
  // read its path, or if the path does not fit (kUnsupported).
  [[nodiscard]] core::ByteSource* OpenAt(const ZipEntry& entry, std::span<char> path, std::size_t& length) noexcept;

  // The result of the last search or opening: kOk if the file opened, kNotFound
  // if the book does not have it, kMore while an opening is in progress, or
  // what failed.
  ZipStatus Status() const noexcept { return status_; }

 private:
  ZipArchive& archive_;
  core::BlockFile& entries_;
  ZipEntryReader& reader_;
  ZipStatus status_ = ZipStatus::kNotOpen;
  struct Lookup {
    std::string_view path;
    ZipArchive::Search search;
  };
  // A match replaces the search so the next step can read the local header.
  std::variant<std::monostate, Lookup, ZipEntry> opening_;
};

}  // namespace bn::epub
