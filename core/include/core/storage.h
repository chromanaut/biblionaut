#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <string_view>

// Files, as the rest of the firmware sees them: the SD card on a device, a
// folder on the desktop.
//
// This is the bare interface a hardware port implements, with one call for each
// operation on the card. Code that reads or writes a file uses BlockFile
// (core/block_file.h), which adds a buffer, a position and the counters. Code
// that must not leave a file half written uses FileReplacement
// (core/file_replacement.h).

namespace bn::core {

// How a storage operation ended.
enum class StorageStatus : std::uint8_t {
  kOk = 0,
  kAbsent,       // There is no storage: no card, or Start() has not succeeded.
  kNotFound,     // No file or directory of that name, or one of the wrong kind.
  kExists,       // Something of that name is already there.
  kBadPath,      // Not a path storage accepts: see IsStoragePath().
  kTooManyOpen,  // No room for another open file.
  kTooBig,       // The file is, or would become, 4 GB or more.
  kNoSpace,      // The storage is full.
  kFailed,       // The card or the file system reported an error, or the request was invalid.
};

// The name of a status, for diagnostics: "ok", "absent", "not found", ...
const char* StorageStatusName(StorageStatus status) noexcept;

enum class OpenMode : std::uint8_t {
  kRead,    // An existing file, for reading only.
  kCreate,  // A new, empty file, for writing and reading back. An existing file of that name is truncated.
  kUpdate,  // An existing file, for reading, overwriting, and writing past its end. Its contents are kept.
};

// An open file. Only meaningful to the Storage that gave it out.
using FileHandle = std::int32_t;
inline constexpr FileHandle kNoFile = -1;

// A directory that is being listed. Only meaningful to the Storage that
// gave it out.
using DirectoryHandle = std::int32_t;
inline constexpr DirectoryHandle kNoDirectory = -1;

struct FileInfo {
  std::uint32_t size = 0;  // Bytes; 0 for a directory.
  bool isDirectory = false;
  // When the file was last written, as a number that changes on each write:
  // FAT's date and time on a card (the date in the top half), seconds since
  // 1970 on the desktop. 0 where storage does not report it.
  std::uint32_t modified = 0;
};

// Whether storage accepts `path`. The rule is the same on every port and
// matches what an SD card's file system can hold, so that a name that works
// on the desktop also works on a device:
//
//   - it starts with '/', and parts are separated by single '/' ("/" alone
//     is the top directory);
//   - it is at most Storage::kMaxPath bytes;
//   - no part is empty, ends in '.' or ' ' (which rules out "." and ".."),
//     or contains a control character or any of \ : * ? " < > |
//
// Upper and lower case are different names here, but an SD card treats
// them as the same: do not rely on either.
bool IsStoragePath(std::string_view path) noexcept;

// Whether `name` could be one part of such a path: the name of a file or a
// directory, without the path to it.
bool IsStorageName(std::string_view name) noexcept;

// One place files are kept. Implemented by each hardware port.
//
// Calls may come from more than one task at once, with two exceptions: any
// one open file is used by one task at a time, and no other call may be in
// progress during Start().
//
// Once a write or a sync of an open file has failed, that open file is
// finished: storage may refuse every later call on it (kFailed), although the
// card works again. What was written to the file since its last successful
// Sync() may be lost, so to try again, close the file, open it again and write
// that data again.
//
// A write that the card rejects also finishes every other open file with
// anything written since its last successful Sync(), and one that was created
// and never synced, because what was written to those may be lost too. It
// finishes every listing. Any other open file goes on as if nothing had
// happened, so code that only reads a file need not know of failed writes.
//
// A read that fails finishes nothing: the next call tries again.
class Storage {
 public:
  // The longest path accepted, in bytes.
  static constexpr std::size_t kMaxPath = 255;

  // Prepares the storage: on a device, finds the card and its file system.
  // Call before anything else. May take several hundred milliseconds.
  //
  // Call it again to look for the card again: after it has failed, or when
  // calls fail that should not, as they all do once someone takes the card
  // out. If the storage is started and its card still answers, Start()
  // changes nothing and returns kOk. Otherwise it looks for a card afresh.
  // A file or a listing that was open before then belongs to a card that
  // has gone, or has changed since: every call on it fails (kFailed), and
  // its owner still closes it, which frees its place among the kMaxOpen.
  [[nodiscard]] virtual StorageStatus Start() noexcept = 0;

  // A failed reliability check stopped access until restart. Unlike a
  // missing card, this cannot be cleared by calling Start() again.
  virtual bool Blocked() const noexcept { return false; }

  // How many files can be open at once, counting each directory that is
  // being listed as one.
  static constexpr std::size_t kMaxOpen = 8;
  // How many of those can be directories.
  static constexpr std::size_t kMaxListed = 2;

  // Opens a file and returns its handle, to pass to Close().
  // Only kMaxOpen files can be open at once (kTooManyOpen).
  //
  // A file has one writer or any number of readers, never both. A file that
  // is open cannot be opened for writing (kCreate, kUpdate), and a file that
  // is open for writing cannot be opened at all (kFailed). Code that reads a
  // file while writing it does both through the same handle.
  [[nodiscard]] virtual std::expected<FileHandle, StorageStatus> Open(std::string_view path,
                                                                      OpenMode mode) noexcept = 0;

  // Closes a file. Data written to it is not safely on the card until Sync()
  // has reported success. Closing does not replace Sync().
  virtual void Close(FileHandle file) noexcept = 0;

  // How many bytes an open file holds.
  [[nodiscard]] virtual std::expected<std::uint32_t, StorageStatus> Size(FileHandle file) noexcept = 0;

  // Reads up to dst.size() bytes starting `offset` bytes into the file.
  // Returns how many it read: fewer than requested only where the file ends,
  // and 0 at or past its end.
  [[nodiscard]] virtual std::expected<std::size_t, StorageStatus> ReadAt(FileHandle file, std::uint32_t offset,
                                                                         std::span<std::uint8_t> dst) noexcept = 0;

  // Writes all of `src` starting `offset` bytes into a file opened with
  // kCreate or kUpdate, overwriting existing bytes and extending past the
  // end. `offset` may be at most the file's size: files have no gaps.
  //
  // If power is lost before Sync() returns, any part of the data written
  // since the last Sync() may be on the card and the rest not. Where the
  // data overwrote other bytes, the old bytes may be there in its place. So
  // overwrite only data that the caller can afford to lose at that moment.
  [[nodiscard]] virtual StorageStatus WriteAt(FileHandle file, std::uint32_t offset,
                                              std::span<const std::uint8_t> src) noexcept = 0;

  // Returns once everything written to the file is safely on the card.
  [[nodiscard]] virtual StorageStatus Sync(FileHandle file) noexcept = 0;

  // Returns what is at `path`, or kNotFound if nothing is.
  [[nodiscard]] virtual std::expected<FileInfo, StorageStatus> Stat(std::string_view path) noexcept = 0;

  // Removes a file or an empty directory. Fails for a file that is open
  // (kFailed).
  [[nodiscard]] virtual StorageStatus Remove(std::string_view path) noexcept = 0;

  // Renames a file or directory, possibly moving it to another directory.
  // Nothing may already have the new name (kExists): an SD card cannot
  // replace one file with another in a single step, and FileReplacement
  // exists to do that safely in several. Fails for a file that is open
  // (kFailed).
  [[nodiscard]] virtual StorageStatus Rename(std::string_view from, std::string_view to) noexcept = 0;

  // Creates a directory. Its parent directory must exist (kNotFound).
  [[nodiscard]] virtual StorageStatus MakeDirectory(std::string_view path) noexcept = 0;

  // Starts listing the directory at `path` and returns the listing's handle,
  // to pass to CloseDirectory(). Returns kNotFound if there is no such
  // directory. Returns kTooManyOpen if kMaxListed directories are already
  // being listed, or if one more listing, counted with the open files, would
  // exceed kMaxOpen.
  [[nodiscard]] virtual std::expected<DirectoryHandle, StorageStatus> OpenDirectory(std::string_view path) noexcept = 0;

  // Gets the next entry in the directory: its name, without the path to it,
  // in the first `length` bytes of `name`, and its details in `info`.
  // `length` is 0 once every entry has been listed. Entries come in no
  // order that can be relied on.
  //
  // Skipped: any entry whose name could not be part of a path here
  // (IsStorageName()) or is longer than `name`, and any entry that is
  // neither a file that could be opened nor a directory. Give `name`
  // kMaxPath bytes so that no entry is skipped for lack of room.
  //
  // Entries created or removed in a directory while it is being listed may
  // or may not appear.
  [[nodiscard]] virtual StorageStatus NextInDirectory(DirectoryHandle directory, std::span<char> name,
                                                      std::size_t& length, FileInfo& info) noexcept = 0;

  // Ends a listing.
  virtual void CloseDirectory(DirectoryHandle directory) noexcept = 0;

 protected:
  ~Storage() = default;  // Never destroyed through the interface.
};

// Creates the directory `path` and each of its parents that does not exist.
// Returns what Storage::MakeDirectory() returns for `path`: kOk if this call
// created it, kExists if it was already there, or why it failed. Where the
// parent exists, which is almost always, it makes one call; otherwise one
// for each level of `path`.
StorageStatus MakeDirectories(Storage& storage, std::string_view path) noexcept;

}  // namespace bn::core
