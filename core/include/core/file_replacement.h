#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "core/block_file.h"
#include "core/storage.h"

namespace bn::core {

// Writes a file so that no reader ever finds it half written.
//
// Whatever happens along the way (the battery dies, the card is pulled out),
// the next reader of the file finds either the previous contents, whole, or
// the new contents, whole. Settings, indexes and any other file that
// replaces an earlier version are written through this class.
//
// An SD card cannot replace one file with another in a single step, so
// FileReplacement takes several steps and uses two names besides the file's
// own:
//
//   1. it writes the new contents to "<path>.tmp" and syncs them;
//   2. it renames that file "<path>.new", a name that means "complete";
//   3. it removes the old file, if there is one;
//   4. it renames "<path>.new" to the path.
//
// If the process is cut short, the files left behind show how far it got,
// and RecoverReplacement() finishes or undoes it: it deletes a ".tmp" file,
// and moves a ".new" file into the file's place. So, to read a file written
// this way, call RecoverReplacement() and then open it.
//
//   FileReplacement replacement(storage, buffer);
//   if (replacement.Begin("/biblionaut/state/settings") == StorageStatus::kOk &&
//       replacement.File().Write(bytes) &&
//       replacement.Commit() == StorageStatus::kOk) { ... }
//
// Used by one task at a time, and only one replacement of a given file at
// a time.
class FileReplacement {
 public:
  // The longest path that can be replaced: the intermediate names are four
  // bytes longer.
  static constexpr std::size_t kMaxPath = Storage::kMaxPath - 4;

  // `buffer` is for the file being written: see BlockFile.
  FileReplacement(Storage& storage, std::span<std::uint8_t> buffer) noexcept : storage_(storage), file_(buffer) {}

  FileReplacement(const FileReplacement&) = delete;
  FileReplacement& operator=(const FileReplacement&) = delete;
  ~FileReplacement() { Abandon(); }

  // Starts writing new contents for `path`, abandoning any contents it had
  // already started. The file's directory must exist.
  [[nodiscard]] StorageStatus Begin(std::string_view path) noexcept;

  // Where the new contents are written, between Begin() and Commit().
  BlockFile& File() noexcept { return file_; }

  // Moves the new contents into the file's place. On kOk they are in place
  // and safe. On any other status the file is either unchanged or, if the
  // failure came late, waiting for RecoverReplacement() to finish the job;
  // either way it is not half written.
  [[nodiscard]] StorageStatus Commit() noexcept;

  // Discards the new contents, leaving the file as it was. Does nothing if
  // no new contents were begun or they have been committed.
  void Abandon() noexcept;

 private:
  Storage& storage_;
  BlockFile file_;
  std::array<char, Storage::kMaxPath + 1> path_{};
  std::size_t pathLength_ = 0;
  bool begun_ = false;
};

// Finishes or undoes a replacement of `path` that was cut short, if there
// is one. Call it before reading a file that FileReplacement writes. kOk
// means the file is now as whole as recovery can make it, which includes
// the file not existing at all.
[[nodiscard]] StorageStatus RecoverReplacement(Storage& storage, std::string_view path) noexcept;

}  // namespace bn::core
