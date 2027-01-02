#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <string_view>

// The interface to files: on a device, the files on the SD card, and on the
// desktop, the files in a folder. Each hardware port implements it, with one
// call for each operation on the card. docs/storage.md describes the ports.
//
// To read or write a file, use BlockFile (core/block_file.h), which adds a
// buffer, a position, and counters. To replace a file so that a power loss
// cannot leave it half written, use FileReplacement (core/file_replacement.h),
// or SlotFile (core/slot_file.h) for a small record.

namespace bn::core {

// The result of a storage operation.
enum class StorageStatus : std::uint8_t {
  kOk = 0,
  kAbsent,       // There is no storage: no card, or Start() has not succeeded.
  kNotFound,     // There is no file or directory of that name, or it is of the wrong kind.
  kExists,       // A file or a directory already has that name.
  kBadPath,      // Storage does not accept the path (IsStoragePath()).
  kTooManyOpen,  // The limit on open files and listings is reached.
  kTooBig,       // The file is, or would become, 4 GB or larger.
  kNoSpace,      // The storage is full.
  kFailed,       // The card or the file system reported an error, or the request was invalid.
};

// Returns the name of a status for diagnostics, such as "not found".
const char* StorageStatusName(StorageStatus status) noexcept;

enum class OpenMode : std::uint8_t {
  kRead,            // An existing file, for reading only.
  kCreate,          // A new, empty file, for writing and reading back. Open() empties an existing file of that name.
  kUpdate,          // An existing file, for reading, overwriting, and appending. It keeps its contents.
  kUpdateOrCreate,  // Like kUpdate, but creates an empty file if the path is missing.
};

// An open file. Pass it only to the Storage that returned it.
using FileHandle = std::int32_t;
inline constexpr FileHandle kNoFile = -1;

// A directory listing. Pass it only to the Storage that returned it.
using DirectoryHandle = std::int32_t;
inline constexpr DirectoryHandle kNoDirectory = -1;

struct FileInfo {
  std::uint32_t size = 0;  // Bytes; 0 for a directory.
  bool isDirectory = false;
  // When the file was last written. A card reports FAT's date in the upper half
  // and FAT's time in the lower half. The desktop reports seconds since 1970. 0
  // if storage does not know it.
  std::uint32_t modified = 0;
};

// Returns whether storage accepts `path`. Every port applies the same rule,
// which allows only the paths that an SD card's file system can hold:
//
// - The path starts with '/', and a single '/' separates its parts. "/" alone
//   is the top directory.
// - It is at most Storage::kMaxPath bytes long.
// - No part is empty, ends in '.' or ' ' (which excludes "." and ".."), or
//   contains a control character or any of \ : * ? " < > |
//
// An SD card treats upper and lower case as the same, but the desktop may treat
// them as different. Do not depend on either.
bool IsStoragePath(std::string_view path) noexcept;

// Returns whether `name` can be one part of such a path: the name of a file or
// a directory, without its path.
bool IsStorageName(std::string_view name) noexcept;

// The storage that holds the files.
//
// More than one task may use a Storage at the same time, with two exceptions.
// Only one task at a time may use an open file, and no other call may be in
// progress during Start().
//
// After a failed write or sync, storage may reject every later call on that
// open file (kFailed), even if the card works again. Data that was written
// since the last successful Sync() may be lost. To retry, close the file, open
// it again, and write that data again.
//
// If the card rejects a write, storage may also reject every later call on any
// other file with unsynced data, on any file that was created and never synced,
// and on every listing. Every other open file continues to work, so code that
// only reads a file can ignore failed writes. After a failed read, the caller
// can read again immediately.
class Storage {
 public:
  // The longest path that storage accepts, in bytes.
  static constexpr std::size_t kMaxPath = 255;

  // Prepares the storage: on a device, finds the card and mounts its file
  // system. Call this before any other function. It can take several hundred
  // milliseconds.
  //
  // To look for the card again, call Start() again, for example after calls
  // begin to fail because someone removed the card. If the card still answers,
  // Start() changes nothing and returns kOk, unless the card rejected a write.
  // Start() then mounts the card again, and the files without unsynced data
  // continue to work. If the card does not answer, Start() looks for a card
  // again, and every later call on a file or a listing that was open fails
  // (kFailed). The caller must still close each of them, because it counts
  // toward kMaxOpen until then.
  [[nodiscard]] virtual StorageStatus Start() noexcept = 0;

  // Returns whether a failed reliability check has blocked the card until the
  // device restarts. Calling Start() again does not help.
  virtual bool Blocked() const noexcept { return false; }

  // How many files and directory listings can be open at the same time.
  static constexpr std::size_t kMaxOpen = 8;
  // How many of these can be directory listings.
  static constexpr std::size_t kMaxListed = 2;

  // Opens a file and returns its handle, which the caller passes to Close().
  // Returns kTooManyOpen if kMaxOpen files and listings are open.
  //
  // A file can have one writer or any number of readers, but not both. Open()
  // returns kFailed for a file that is already open if either handle would be
  // for writing. Use the same handle to read and write the file.
  [[nodiscard]] virtual std::expected<FileHandle, StorageStatus> Open(std::string_view path,
                                                                      OpenMode mode) noexcept = 0;

  // Closes a file. This does not replace Sync(): written data is safe only
  // after Sync() has returned kOk.
  virtual void Close(FileHandle file) noexcept = 0;

  // Returns the size of an open file, in bytes.
  [[nodiscard]] virtual std::expected<std::uint32_t, StorageStatus> Size(FileHandle file) noexcept = 0;

  // Reads up to dst.size() bytes, starting at `offset`. Returns the number of
  // bytes read, which is smaller than requested only if the file ends first,
  // and 0 at or past the end of the file.
  [[nodiscard]] virtual std::expected<std::size_t, StorageStatus> ReadAt(FileHandle file, std::uint32_t offset,
                                                                         std::span<std::uint8_t> dst) noexcept = 0;

  // Writes all of `src` at `offset` into a file open for writing. It overwrites
  // existing bytes and can extend the file. The offset must not exceed the file
  // size, because files have no gaps.
  //
  // If the power fails before Sync() returns, the card may have stored any part
  // of the data that was written since the last Sync(). Where that data
  // overwrote other bytes, either version may remain. So overwrite only data
  // that the caller can afford to lose.
  [[nodiscard]] virtual StorageStatus WriteAt(FileHandle file, std::uint32_t offset,
                                              std::span<const std::uint8_t> src) noexcept = 0;

  // Returns kOk once all data that the caller wrote to the file is safely on
  // the card.
  [[nodiscard]] virtual StorageStatus Sync(FileHandle file) noexcept = 0;

  // Returns the details of the file or directory at `path`, or kNotFound.
  [[nodiscard]] virtual std::expected<FileInfo, StorageStatus> Stat(std::string_view path) noexcept = 0;

  // Removes a file or an empty directory. Returns kFailed if the file is open.
  [[nodiscard]] virtual StorageStatus Remove(std::string_view path) noexcept = 0;

  // Renames a file or directory, and can move it to another directory. Returns
  // kExists if the new name is in use, because an SD card cannot replace one
  // file with another in a single operation (FileReplacement does so in
  // several). Returns kFailed if the file is open.
  [[nodiscard]] virtual StorageStatus Rename(std::string_view from, std::string_view to) noexcept = 0;

  // Creates a directory. Returns kNotFound if its parent does not exist.
  [[nodiscard]] virtual StorageStatus MakeDirectory(std::string_view path) noexcept = 0;

  // Starts listing the directory at `path`, and returns a handle, which the
  // caller passes to CloseDirectory(). Returns kNotFound if there is no such
  // directory, and kTooManyOpen if kMaxListed listings, or kMaxOpen files and
  // listings together, are already open.
  [[nodiscard]] virtual std::expected<DirectoryHandle, StorageStatus> OpenDirectory(std::string_view path) noexcept = 0;

  // Returns the next entry of the directory: its name, without the path, in the
  // first `length` bytes of `name`, and its details in `info`. `length` is 0
  // after the last entry. The order of the entries is not defined.
  //
  // It skips an entry whose name is not valid here (IsStorageName()) or is
  // longer than `name`, and an entry that is neither a directory nor a file
  // that Open() accepts. Give `name` kMaxPath bytes, so that every valid name
  // fits.
  //
  // If an entry is created or removed during the listing, the listing may or
  // may not include it.
  [[nodiscard]] virtual StorageStatus NextInDirectory(DirectoryHandle directory, std::span<char> name,
                                                      std::size_t& length, FileInfo& info) noexcept = 0;

  // Ends a listing.
  virtual void CloseDirectory(DirectoryHandle directory) noexcept = 0;

 protected:
  ~Storage() = default;  // Never destroyed through the interface.
};

// Creates the directory `path` and every missing directory above it. Returns
// what Storage::MakeDirectory() returns for `path`, such as kExists if the
// directory already exists, or the error of the level that failed. If the
// parent exists, this function makes only one call to storage.
StorageStatus MakeDirectories(Storage& storage, std::string_view path) noexcept;

}  // namespace bn::core
