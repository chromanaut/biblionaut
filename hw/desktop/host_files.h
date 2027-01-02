#pragma once

#include <cstdint>
#include <memory>
#include <span>
#include <string>

// Access to the computer's files through one interface for every system that
// the desktop build supports. The desktop's card (desktop/folder_storage.h) and
// the tools' card (tools/support/one_file.h) use it. host_files_posix.cpp
// implements it for macOS and Linux, and host_files_windows.cpp for Windows.
//
// A path is UTF-8, with '/' between its parts (Windows also accepts '\'). A
// call that fails sets errno to the same value on every system: ENOENT for a
// path that does not exist, EEXIST, ENOTEMPTY, EISDIR, ENOSPC, and so on.

namespace bn::hw::host {

// The computer's description of a file or a directory.
struct Entry {
  bool isDirectory = false;
  bool isFile = false;  // A regular file, and not a directory or a device.
  std::uint64_t size = 0;
  std::int64_t modified = 0;  // The time of the last write, in seconds since the start of 1970.
};

// The purpose for which a caller opens a file.
enum class OpenFor : std::uint8_t {
  kReading,           // The existing file, for reading.
  kMaking,            // An empty file, which Open() creates or empties, for writing and reading.
  kChanging,          // The existing file, for writing and reading.
  kChangingOrMaking,  // Like kChanging, but creates the file if it is missing.
};

// Opens the file at `path` and returns its descriptor, or -1. Fails with EISDIR
// for a directory, for every value of `how`. Child processes do not inherit the
// descriptor.
int Open(const std::string& path, OpenFor how) noexcept;
void Close(int file) noexcept;

// Reads the file from `offset` on into `into`. Returns the number of bytes
// read, or -1 on failure. The number is less than requested only at the end of
// the file.
std::int64_t ReadAt(int file, std::span<std::uint8_t> into, std::uint64_t offset) noexcept;
// Writes all of `from` at `offset`. Returns 0, or -1.
int WriteAt(int file, std::span<const std::uint8_t> from, std::uint64_t offset) noexcept;
// Flushes the file's written data to the disk. Returns 0, or -1.
int Sync(int file) noexcept;

// Describe an open file, or the file or directory at `path`. Each follows a
// link to its target. Returns 0, or -1.
int Describe(int file, Entry& entry) noexcept;
int Describe(const std::string& path, Entry& entry) noexcept;

// Each returns 0, or -1.
int MakeDirectory(const std::string& path) noexcept;
int RemoveFile(const std::string& path) noexcept;
// Removes an empty directory. Fails with ENOTEMPTY if the directory is not
// empty. (The name RemoveDirectory is not available, because windows.h defines
// it.)
int RemoveEmptyDirectory(const std::string& path) noexcept;
int Rename(const std::string& from, const std::string& to) noexcept;

// Lists a directory, one entry at a time.
class Listing final {
 public:
  // Opens the directory at `path` for listing. On failure, returns null and
  // sets errno, to ENOTDIR or ENOENT if `path` is a file.
  static std::unique_ptr<Listing> Open(const std::string& path);

  Listing(const Listing&) = delete;
  Listing& operator=(const Listing&) = delete;
  ~Listing();

  // Reads the next entry, and sets its name and description. Returns false with
  // errno 0 at the end, and false with errno set if listing failed. The entries
  // may include "." and "..". If an entry was removed after it was listed, or
  // is a broken link, neither isFile nor isDirectory is set.
  bool Next(std::string& name, Entry& entry);

 private:
  struct Place;  // Each system defines its own.
  explicit Listing(std::unique_ptr<Place> place);
  std::unique_ptr<Place> place_;
};

}  // namespace bn::hw::host
