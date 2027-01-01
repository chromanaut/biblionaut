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

// The EPUB that a book's bundle was made from, for reading its pictures
// (docs/page-pictures.md, The book's EPUB).
//
// The caller gives the path and what the bundle records of the EPUB. The
// class opens the file only if both its length and the checksum of its ZIP
// directory match, and checks it once for as long as it stays open. The
// memory for the open file is allocated and released apart from the path, so
// that another worker can have it between pages.
class BookEpub final {
 public:
  // What a bundle records of its EPUB.
  struct Identity {
    std::uint32_t bytes = 0;
    std::uint32_t directoryChecksum = 0;
  };
  enum class Search : std::uint8_t {
    kMore,    // Call Step() again.
    kOpen,    // The EPUB is open: call OpenEntry().
    kAbsent,  // The file at the path is missing, or is not the EPUB.
  };
  // The size of the file's block.
  static constexpr std::size_t kBlockBytes = 4096;

  // `storage` must outlive this.
  explicit BookEpub(core::Storage& storage) noexcept : storage_(storage) {}

  // Sets the path of the book's EPUB, or none if it is empty, and closes the
  // EPUB of the book before. Does not look for the file yet.
  void Book(std::string_view path);

  // Allocates the memory for the open file, in the regions or on the heap
  // where they are null. Returns false, and keeps none, if there is no room.
  [[nodiscard]] bool Allocate(WorkspaceRegion* block, WorkspaceRegion* rest) noexcept;
  bool Allocated() const noexcept { return sum_ != nullptr; }
  // Closes the file and frees the memory. Found() still reports an EPUB that
  // was open, until Forget(), and the next Step() checks it again.
  void Release() noexcept;
  void Forget() noexcept;

  // One step of finding the EPUB: a look at the file's size that also opens it,
  // or one read of its directory into `page`. Needs Allocate().
  [[nodiscard]] Search Step(const Identity& identity, std::span<std::uint8_t> page) noexcept;
  // Opens an entry of the EPUB from its start. Opens the file again first if the
  // card has failed a read of it. Returns false if it cannot.
  [[nodiscard]] bool OpenEntry(const epub::ZipEntry& entry, epub::ZipEntryReader& reader) noexcept;

  // Whether the EPUB was found, and its path if it was.
  bool Found() const noexcept { return state_ == State::kOpen || state_ == State::kReleased; }
  std::string_view Path() const noexcept { return Found() ? std::string_view(path_) : std::string_view(); }

 private:
  enum class State : std::uint8_t {
    kUnknown,  // Not looked for.
    kSumming,  // A file of the right length is open, and its directory's checksum is being computed.
    kOpen,
    kReleased,  // Found, and then closed by Release().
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
