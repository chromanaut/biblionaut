#include "core/file_replacement.h"

#include <cstring>
#include <expected>

namespace bn::core {

namespace {

constexpr std::string_view kBeingWritten = ".tmp";
constexpr std::string_view kComplete = ".new";

using PathBuffer = std::array<char, Storage::kMaxPath + 1>;

// Returns `path` followed by `suffix`, in `buffer`. The path must be at most
// FileReplacement::kMaxPath bytes long.
std::string_view WithSuffix(std::string_view path, std::string_view suffix, PathBuffer& buffer) noexcept {
  std::memcpy(buffer.data(), path.data(), path.size());
  std::memcpy(buffer.data() + path.size(), suffix.data(), suffix.size());
  return {buffer.data(), path.size() + suffix.size()};
}

// Removes the file at `path`. Returns kOk if it does not exist.
StorageStatus RemoveIfThere(Storage& storage, std::string_view path) noexcept {
  const StorageStatus status = storage.Remove(path);
  return status == StorageStatus::kNotFound ? StorageStatus::kOk : status;
}

}  // namespace

StorageStatus FileReplacement::Begin(std::string_view path) noexcept {
  Abandon();
  if (path.size() > kMaxPath || !IsStoragePath(path) || path.size() == 1) {
    return StorageStatus::kBadPath;
  }
  std::memcpy(path_.data(), path.data(), path.size());
  pathLength_ = path.size();

  PathBuffer buffer{};
  const StorageStatus status = file_.Open(storage_, WithSuffix(path, kBeingWritten, buffer), OpenMode::kCreate);
  begun_ = status == StorageStatus::kOk;
  return status;
}

StorageStatus FileReplacement::Commit() noexcept {
  if (!begun_) {
    return StorageStatus::kFailed;
  }
  const std::string_view path(path_.data(), pathLength_);
  PathBuffer beingWritten{};
  PathBuffer complete{};
  const std::string_view tmp = WithSuffix(path, kBeingWritten, beingWritten);
  const std::string_view next = WithSuffix(path, kComplete, complete);

  // Until the rename to ".new", abandoning the replacement leaves the old file
  // untouched.
  if (!file_.Sync()) {
    const StorageStatus status = file_.LastStatus();
    Abandon();
    return status;
  }
  file_.Close();
  StorageStatus status =
      RemoveIfThere(storage_, next);  // An earlier replacement may have been interrupted and not recovered.
  if (status == StorageStatus::kOk) {
    status = storage_.Rename(tmp, next);
  }
  if (status != StorageStatus::kOk) {
    Abandon();
    return status;
  }

  // The ".new" file marks the new contents as complete. If a step below fails,
  // or the power fails before it, RecoverReplacement() performs the step.
  begun_ = false;
  status = RemoveIfThere(storage_, path);
  if (status == StorageStatus::kOk) {
    status = storage_.Rename(next, path);
  }
  return status;
}

void FileReplacement::Abandon() noexcept {
  if (!begun_) {
    return;
  }
  begun_ = false;
  file_.Close();
  PathBuffer buffer{};
  // If this fails, RecoverReplacement() deletes the file later.
  (void)storage_.Remove(WithSuffix({path_.data(), pathLength_}, kBeingWritten, buffer));
}

StorageStatus RecoverReplacement(Storage& storage, std::string_view path) noexcept {
  if (path.size() > FileReplacement::kMaxPath || !IsStoragePath(path) || path.size() == 1) {
    return StorageStatus::kBadPath;
  }
  // Use one buffer for one name at a time, to save stack.
  PathBuffer buffer{};

  // The writer never finished a ".tmp" file, so its contents may be incomplete.
  StorageStatus status = RemoveIfThere(storage, WithSuffix(path, kBeingWritten, buffer));
  if (status != StorageStatus::kOk) {
    return status;
  }

  // A ".new" file is complete, so it replaces the old file, which may still be
  // there.
  const std::string_view next = WithSuffix(path, kComplete, buffer);
  if (const std::expected<FileInfo, StorageStatus> found = storage.Stat(next); !found) {
    return found.error() == StorageStatus::kNotFound ? StorageStatus::kOk : found.error();
  }
  status = RemoveIfThere(storage, path);
  if (status != StorageStatus::kOk) {
    return status;
  }
  return storage.Rename(next, path);
}

}  // namespace bn::core
