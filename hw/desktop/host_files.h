#pragma once

#include <cstdint>
#include <memory>
#include <span>
#include <string>

// The computer's own files, reached the same way on every system the
// desktop builds for. The desktop's stand-in for the card
// (desktop/folder_storage.h) and the tools' (tools/support/one_file.h) are
// made of these calls; host_files_posix.cpp makes them of macOS's and
// Linux's, and host_files_windows.cpp of Windows'.
//
// A path is UTF-8, its parts separated by '/' (Windows takes '\' as well).
// A call that fails says why as the C library does, in errno, with the
// same values on every system: ENOENT for what is not there, EEXIST,
// ENOTEMPTY, EISDIR, ENOSPC and the rest.

namespace bn::hw::host {

// What the computer says of a file or a directory.
struct Entry {
  bool isDirectory = false;
  bool isFile = false;  // A file of the plain kind: no directory, device or anything else.
  std::uint64_t size = 0;
  std::int64_t modified = 0;  // When it was last written, in seconds since 1970 began.
};

// What a file is opened for.
enum class OpenFor : std::uint8_t {
  kReading,   // As it is, to be read.
  kMaking,    // Made new and empty, to be written and read.
  kChanging,  // As it is, to be written and read.
};

// Opens the file at `path`: its descriptor, or -1. A directory is not
// opened, whatever for: that fails with EISDIR. The descriptor is not
// passed on to programs this one starts.
int Open(const std::string& path, OpenFor how) noexcept;
void Close(int file) noexcept;

// Reads into `into` what the file holds from `offset` on: how many bytes,
// which is fewer than asked for only at the end of the file; or -1.
std::int64_t ReadAt(int file, std::span<std::uint8_t> into, std::uint64_t offset) noexcept;
// Writes all of `from` at `offset`: 0, or -1.
int WriteAt(int file, std::span<const std::uint8_t> from, std::uint64_t offset) noexcept;
// Has what was written kept by the disk: 0, or -1.
int Sync(int file) noexcept;

// What is said of an open file, or of whatever is at `path`, following a
// link to what it links to: 0, or -1.
int Describe(int file, Entry& entry) noexcept;
int Describe(const std::string& path, Entry& entry) noexcept;

// Each 0, or -1.
int MakeDirectory(const std::string& path) noexcept;
int RemoveFile(const std::string& path) noexcept;
// Only an empty directory: ENOTEMPTY otherwise. (Not RemoveDirectory, which
// windows.h takes for a name of its own.)
int RemoveEmptyDirectory(const std::string& path) noexcept;
int Rename(const std::string& from, const std::string& to) noexcept;

// A directory being listed, an entry at a time.
class Listing final {
 public:
  // The directory at `path`, to be listed; or null, with errno set: ENOTDIR
  // or ENOENT where `path` is a file.
  static std::unique_ptr<Listing> Open(const std::string& path);

  Listing(const Listing&) = delete;
  Listing& operator=(const Listing&) = delete;
  ~Listing();

  // The next entry: true, with its name and what is said of it; false at
  // the end, with errno 0, or where listing failed, with errno set. The
  // entries "." and ".." may be among them. One that cannot be looked at,
  // gone since it was listed or a link to nothing, comes with neither
  // isFile nor isDirectory.
  bool Next(std::string& name, Entry& entry);

 private:
  struct Place;  // Each system's own.
  explicit Listing(std::unique_ptr<Place> place);
  std::unique_ptr<Place> place_;
};

}  // namespace bn::hw::host
