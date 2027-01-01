#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "core/block_file.h"
#include "core/storage.h"

namespace bn::core {

// Replaces the contents of a file safely. If the power fails or someone removes
// the card during the replacement, RecoverReplacement() restores either all of
// the previous contents or all of the new ones.
//
// An SD card cannot replace one file with another in a single operation, so
// FileReplacement uses two more names:
//
//  1. It writes the new contents to "<path>.tmp", and syncs them.
//  2. It renames that file to "<path>.new", which marks it as complete.
//  3. It removes the old file, if there is one.
//  4. It renames "<path>.new" to the path.
//
// Call RecoverReplacement() before you read a file that this class writes.
// It deletes a ".tmp" file, and moves a ".new" file to the path.
//
//  FileReplacement replacement(storage, buffer);
//  if (replacement.Begin("/folder/file") == StorageStatus::kOk &&
//      replacement.File().Write(bytes) &&
//      replacement.Commit() == StorageStatus::kOk) { ... }
//
// Used by one task at a time. Never let two objects replace the same file at
// the same time.
class FileReplacement {
 public:
  // The longest path of a file to replace. The temporary names are four bytes
  // longer.
  static constexpr std::size_t kMaxPath = Storage::kMaxPath - 4;

  // `storage` and `buffer` must outlast this object. The file that it writes
  // uses `buffer` (BlockFile).
  FileReplacement(Storage& storage, std::span<std::uint8_t> buffer) noexcept : storage_(storage), file_(buffer) {}

  FileReplacement(const FileReplacement&) = delete;
  FileReplacement& operator=(const FileReplacement&) = delete;
  ~FileReplacement() { Abandon(); }

  // Starts writing new contents for `path`. It first abandons any new contents
  // that it has not committed. The file's directory must exist.
  [[nodiscard]] StorageStatus Begin(std::string_view path) noexcept;

  // Returns the file to write the new contents to, between Begin() and
  // Commit().
  BlockFile& File() noexcept { return file_; }

  // Moves the new contents to the path. After kOk, they are safely in place.
  // After any other status, the file is either unchanged or missing, and never
  // half written. If a step after the rename to ".new" failed,
  // RecoverReplacement() completes the replacement.
  [[nodiscard]] StorageStatus Commit() noexcept;

  // Discards the new contents, and leaves the file unchanged. Does nothing if
  // there are no new contents, or if Commit() has made them permanent.
  void Abandon() noexcept;

 private:
  Storage& storage_;
  BlockFile file_;
  std::array<char, Storage::kMaxPath + 1> path_{};
  std::size_t pathLength_ = 0;
  bool begun_ = false;
};

// Completes or undoes an interrupted replacement of `path`, if there is one.
// Call this before you read a file that FileReplacement writes. kOk means that
// the file is whole, or does not exist.
[[nodiscard]] StorageStatus RecoverReplacement(Storage& storage, std::string_view path) noexcept;

}  // namespace bn::core
