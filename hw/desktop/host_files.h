#pragma once

#include <cstdint>
#include <memory>
#include <span>
#include <string>

// Access to the computer's own files, the same on every system the desktop
// builds for. The desktop's stand-in for the card (desktop/folder_storage.h)
// and the tools' stand-in (tools/support/one_file.h) are built on these
// calls. host_files_posix.cpp implements them with macOS's and Linux's
// calls, and host_files_windows.cpp with Windows' calls.
//
// A path is UTF-8, with its parts separated by '/' (Windows also accepts
// '\'). A call that fails reports why as the C library does, in errno, with
// the same values on every system: ENOENT for a path that does not exist,
// EEXIST, ENOTEMPTY, EISDIR, ENOSPC and the rest.

namespace bn::hw::host {

// What the computer reports about a file or a directory.
struct Entry {
  bool isDirectory = false;
  bool isFile = false;  // A regular file: not a directory, device or anything else.
  std::uint64_t size = 0;
  std::int64_t modified = 0;  // When it was last written, in seconds since 1970 began.
};

// What a file is opened for.
enum class OpenFor : std::uint8_t {
  kReading,   // The existing file, for reading.
  kMaking,    // A new, empty file, for writing and reading.
  kChanging,  // The existing file, for writing and reading.
};

// Opens the file at `path` and returns its descriptor, or -1. Opening a
// directory fails with EISDIR, whatever `how` is. Programs that this one
// starts do not inherit the descriptor.
int Open(const std::string& path, OpenFor how) noexcept;
void Close(int file) noexcept;

// Reads into `into` the file's contents from `offset` on. Returns the number
// of bytes read, which is fewer than requested only at the end of the file,
// or -1.
std::int64_t ReadAt(int file, std::span<std::uint8_t> into, std::uint64_t offset) noexcept;
// Writes all of `from` at `offset`. Returns 0, or -1.
int WriteAt(int file, std::span<const std::uint8_t> from, std::uint64_t offset) noexcept;
// Flushes what was written to the disk. Returns 0, or -1.
int Sync(int file) noexcept;

// Describes an open file, or whatever is at `path`, following a link to its
// target. Returns 0, or -1.
int Describe(int file, Entry& entry) noexcept;
int Describe(const std::string& path, Entry& entry) noexcept;

// Each returns 0, or -1.
int MakeDirectory(const std::string& path) noexcept;
int RemoveFile(const std::string& path) noexcept;
// Removes only an empty directory, and fails with ENOTEMPTY for any other.
// (It is not named RemoveDirectory, because windows.h defines that name.)
int RemoveEmptyDirectory(const std::string& path) noexcept;
int Rename(const std::string& from, const std::string& to) noexcept;

// A directory being listed, an entry at a time.
class Listing final {
 public:
  // Opens the directory at `path` for listing. Returns null on failure, with
  // errno set: ENOTDIR or ENOENT where `path` is a file.
  static std::unique_ptr<Listing> Open(const std::string& path);

  Listing(const Listing&) = delete;
  Listing& operator=(const Listing&) = delete;
  ~Listing();

  // Reads the next entry. Returns true, with the entry's name and
  // description. Returns false at the end, with errno 0, or where listing
  // failed, with errno set. The entries may include "." and "..". An entry
  // that cannot be examined, because it was removed after it was listed or
  // is a link to nothing, has neither isFile nor isDirectory set.
  bool Next(std::string& name, Entry& entry);

 private:
  struct Place;  // Each system defines its own.
  explicit Listing(std::unique_ptr<Place> place);
  std::unique_ptr<Place> place_;
};

}  // namespace bn::hw::host
