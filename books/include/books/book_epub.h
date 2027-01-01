#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>

#include "books/workspace.h"
#include "core/block_file.h"
#include "core/storage.h"
#include "epub/zip.h"

namespace bn::reader {

// Opens the EPUB from which a book's bundle was made, to read its pictures
// (docs/page-pictures.md, The book's EPUB).
//
// The caller gives the EPUB's path, and the length and the checksum that the
// bundle records. Step() rejects a file that does not match both. It checks the
// file once, and again after Release() has closed it.
//
// Release() frees the memory for the open file but keeps the path, so that other
// code can use that memory between pages.
class BookEpub final {
 public:
  // The EPUB's length and the checksum of its ZIP directory, as the bundle
  // records them.
  struct Identity {
    std::uint32_t bytes = 0;
    std::uint32_t directoryChecksum = 0;
  };
  enum class Search : std::uint8_t {
    kMore,    // Call Step() again.
    kOpen,    // The EPUB is open. Call OpenEntry().
    kAbsent,  // The file at the path is missing, or is not the EPUB.
  };
  // The size of the buffer for the file.
  static constexpr std::size_t kBlockBytes = 4096;

  // `storage` must outlive this object.
  explicit BookEpub(core::Storage& storage) noexcept : storage_(storage) {}

  // Closes the previous book's EPUB, and sets the path of this book's EPUB. An
  // empty path means that the book has no EPUB. Step() looks for the file.
  void Book(std::string_view path);

  // Allocates the memory for the open file: the buffer in `block`, and the rest
  // in `rest`, or on the heap if the region is null. If an allocation fails,
  // frees everything and returns false.
  [[nodiscard]] bool Allocate(WorkspaceRegion* block, WorkspaceRegion* rest) noexcept;
  bool Allocated() const noexcept { return sum_ != nullptr; }
  // Closes the file and frees the memory. If the EPUB was open, Found() still
  // returns true, and the next Step() checks the file again.
  void Release() noexcept;
  // Makes Found() return false if Release() has closed the file. Has no effect
  // while the file is open.
  void Forget() noexcept;

  // Does one step of finding the EPUB: compares the file's size and opens the
  // file, or reads a part of its directory into `page`. Call Allocate() first.
  [[nodiscard]] Search Step(const Identity& identity, std::span<std::uint8_t> page) noexcept;
  // Opens an entry of the EPUB from its start. If the card has failed a read of
  // the file, first opens the file again. Returns false on failure.
  [[nodiscard]] bool OpenEntry(const epub::ZipEntry& entry, epub::ZipEntryReader& reader) noexcept;

  // Found() returns whether Step() has found the EPUB. Path() then returns its
  // path, and otherwise an empty text.
  bool Found() const noexcept { return state_ == State::kOpen || state_ == State::kReleased; }
  std::string_view Path() const noexcept { return Found() ? std::string_view(path_) : std::string_view(); }

 private:
  enum class State : std::uint8_t {
    kUnknown,  // The next Step() looks for the file.
    kSumming,  // A file of the right length is open, and Step() is computing its directory's checksum.
    kOpen,
    kReleased,  // Step() found the EPUB, and Release() then closed it.
    kAbsent,
  };

  bool Open(const Identity& identity, std::span<std::uint8_t> page) noexcept;

  core::Storage& storage_;
  std::string path_;
  State state_ = State::kUnknown;
  WorkspacePtr<std::uint8_t[]> block_;
  WorkspacePtr<core::BlockFile> file_;
  WorkspacePtr<epub::ZipArchive> archive_;
  WorkspacePtr<epub::ZipDirectorySum> sum_;
};

}  // namespace bn::reader
