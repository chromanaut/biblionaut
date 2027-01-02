#include "desktop/folder_storage.h"

#include <algorithm>
#include <cerrno>
#include <cstdint>
#include <cstring>
#include <expected>
#include <limits>
#include <utility>

#include "core/trace.h"
#include "desktop/host_files.h"
#include "hw/trace_ids.h"

namespace bn::hw {

namespace {

using core::StorageStatus;

constexpr std::uint64_t kLargestFile = std::numeric_limits<std::uint32_t>::max();

// Converts an errno value to a storage status.
StorageStatus FromErrno(int error) noexcept {
  switch (error) {
    case ENOENT:
    case ENOTDIR:
      return StorageStatus::kNotFound;
    case EEXIST:
      return StorageStatus::kExists;
    case ENOSPC:
#ifdef EDQUOT  // Windows has no quotas, and no such error.
    case EDQUOT:
#endif
      return StorageStatus::kNoSpace;
    case EFBIG:
      return StorageStatus::kTooBig;
    default:
      return StorageStatus::kFailed;
  }
}

}  // namespace

FolderStorage::FolderStorage(std::string folder) : folder_(std::move(folder)) {}

FolderStorage::~FolderStorage() {
  for (const OpenFile& file : open_) {
    if (file.descriptor >= 0) {
      host::Close(file.descriptor);
    }
  }
}

StorageStatus FolderStorage::Start() noexcept {
  const std::lock_guard lock(mutex_);
  host::Entry found;
  started_ = !folder_.empty() && host::Describe(folder_, found) == 0 && found.isDirectory;
  return started_ ? StorageStatus::kOk : StorageStatus::kAbsent;
}

StorageStatus FolderStorage::Locate(std::string_view path, std::string& hostPath) const {
  if (!started_) {
    return StorageStatus::kAbsent;
  }
  // IsStoragePath() also keeps a path inside the folder, because it rejects
  // "..".
  if (!core::IsStoragePath(path)) {
    return StorageStatus::kBadPath;
  }
  hostPath = folder_;
  if (path.size() > 1) {
    hostPath.append(path);
  }
  return StorageStatus::kOk;
}

FolderStorage::OpenFile* FolderStorage::Find(core::FileHandle file) noexcept {
  if (file < 0 || static_cast<std::size_t>(file) >= open_.size()) {
    return nullptr;
  }
  OpenFile& found = open_[static_cast<std::size_t>(file)];
  return found.descriptor >= 0 ? &found : nullptr;
}

bool FolderStorage::IsOpen(std::string_view path) const {
  for (const OpenFile& file : open_) {
    if (file.descriptor >= 0 && file.path == path) {
      return true;
    }
  }
  return false;
}

bool FolderStorage::IsOpenForWriting(std::string_view path) const {
  return std::ranges::any_of(
      open_, [&](const OpenFile& file) { return file.descriptor >= 0 && file.writable && file.path == path; });
}

std::size_t FolderStorage::OpenCount() const noexcept {
  const auto files = std::count_if(open_.begin(), open_.end(), [](const OpenFile& f) { return f.descriptor >= 0; });
  const auto directories = std::count_if(listed_.begin(), listed_.end(),
                                         [](const std::unique_ptr<host::Listing>& d) { return d != nullptr; });
  return static_cast<std::size_t>(files + directories);
}

std::expected<core::FileHandle, StorageStatus> FolderStorage::Open(std::string_view path,
                                                                   core::OpenMode mode) noexcept {
  const std::lock_guard lock(mutex_);
  BN_TRACE_PROFILE_SCOPE_ARG(kSpanSdOpen, static_cast<std::uint32_t>(mode));
  std::string hostPath;
  if (const StorageStatus status = Locate(path, hostPath); status != StorageStatus::kOk) {
    return std::unexpected(status);
  }
  std::size_t place = 0;
  while (place < open_.size() && open_[place].descriptor >= 0) {
    ++place;
  }
  if (place == open_.size() || OpenCount() >= kMaxOpen) {
    return std::unexpected(StorageStatus::kTooManyOpen);
  }
  const bool writing = mode != core::OpenMode::kRead;
  if ((writing && IsOpen(path)) || IsOpenForWriting(path)) {
    return std::unexpected(StorageStatus::kFailed);  // One writer or any number of readers, as on a card.
  }

  host::OpenFor how = host::OpenFor::kReading;
  if (mode == core::OpenMode::kCreate) {
    how = host::OpenFor::kMaking;
  } else if (mode == core::OpenMode::kUpdateOrCreate) {
    how = host::OpenFor::kChangingOrMaking;
  } else if (mode == core::OpenMode::kUpdate) {
    how = host::OpenFor::kChanging;
  }
  const int descriptor = host::Open(hostPath, how);
  if (descriptor < 0) {
    // Open() reports a directory as a missing file if the caller wants to read
    // or change it. If the caller wants to create a file there, Open() reports
    // the computer's error.
    return std::unexpected(errno == EISDIR && mode != core::OpenMode::kCreate ? StorageStatus::kNotFound
                                                                              : FromErrno(errno));
  }
  host::Entry found;
  if (host::Describe(descriptor, found) != 0 || !found.isFile) {
    host::Close(descriptor);
    return std::unexpected(StorageStatus::kNotFound);  // Open() accepts only regular files.
  }
  if (found.size > kLargestFile) {
    host::Close(descriptor);
    return std::unexpected(StorageStatus::kTooBig);
  }
  open_[place] = OpenFile{.descriptor = descriptor, .writable = writing, .path = std::string(path)};
  return static_cast<core::FileHandle>(place);
}

void FolderStorage::Close(core::FileHandle file) noexcept {
  const std::lock_guard lock(mutex_);
  BN_TRACE_PROFILE_SCOPE(kSpanSdClose);
  if (OpenFile* found = Find(file); found != nullptr) {
    host::Close(found->descriptor);
    *found = OpenFile{};
  }
}

std::expected<std::uint32_t, StorageStatus> FolderStorage::Size(core::FileHandle file) noexcept {
  const std::lock_guard lock(mutex_);
  const OpenFile* found = Find(file);
  host::Entry entry;
  if (found == nullptr || host::Describe(found->descriptor, entry) != 0) {
    return std::unexpected(StorageStatus::kFailed);
  }
  return static_cast<std::uint32_t>(entry.size);
}

std::expected<std::size_t, StorageStatus> FolderStorage::ReadAt(core::FileHandle file, std::uint32_t offset,
                                                                std::span<std::uint8_t> dst) noexcept {
  int descriptor = -1;
  {
    const std::lock_guard lock(mutex_);
    const OpenFile* found = Find(file);
    if (found == nullptr) {
      return std::unexpected(StorageStatus::kFailed);
    }
    descriptor = found->descriptor;
  }
  // Each open file has one user, so reading it does not need the lock.
  BN_TRACE_SCOPE_ARG(kSpanSdRead, static_cast<std::uint32_t>(dst.size()));
  const std::int64_t count = host::ReadAt(descriptor, dst, offset);
  if (count < 0) {
    return std::unexpected(StorageStatus::kFailed);
  }
  return static_cast<std::size_t>(count);
}

StorageStatus FolderStorage::WriteAt(core::FileHandle file, std::uint32_t offset,
                                     std::span<const std::uint8_t> src) noexcept {
  int descriptor = -1;
  {
    const std::lock_guard lock(mutex_);
    const OpenFile* found = Find(file);
    if (found == nullptr || !found->writable) {
      return StorageStatus::kFailed;
    }
    descriptor = found->descriptor;
  }
  host::Entry entry;
  if (host::Describe(descriptor, entry) != 0 || offset > entry.size) {
    return StorageStatus::kFailed;  // A write cannot leave a gap after the end of the file.
  }
  if (src.size() > std::numeric_limits<std::uint32_t>::max() - offset) {
    return StorageStatus::kTooBig;
  }
  BN_TRACE_SCOPE_ARG(kSpanSdWrite, static_cast<std::uint32_t>(src.size()));
  return host::WriteAt(descriptor, src, offset) == 0 ? StorageStatus::kOk : FromErrno(errno);
}

StorageStatus FolderStorage::Sync(core::FileHandle file) noexcept {
  int descriptor = -1;
  {
    const std::lock_guard lock(mutex_);
    const OpenFile* found = Find(file);
    if (found == nullptr) {
      return StorageStatus::kFailed;
    }
    descriptor = found->descriptor;
  }
  BN_TRACE_SCOPE(kSpanSdSync);
  return host::Sync(descriptor) == 0 ? StorageStatus::kOk : FromErrno(errno);
}

std::expected<core::FileInfo, StorageStatus> FolderStorage::Stat(std::string_view path) noexcept {
  const std::lock_guard lock(mutex_);
  BN_TRACE_PROFILE_SCOPE(kSpanSdStat);
  std::string hostPath;
  if (const StorageStatus status = Locate(path, hostPath); status != StorageStatus::kOk) {
    return std::unexpected(status);
  }
  host::Entry found;
  if (host::Describe(hostPath, found) != 0) {
    return std::unexpected(FromErrno(errno));
  }
  if (!found.isDirectory && found.size > kLargestFile) {
    return std::unexpected(StorageStatus::kTooBig);
  }
  return core::FileInfo{.size = found.isDirectory ? 0 : static_cast<std::uint32_t>(found.size),
                        .isDirectory = found.isDirectory,
                        .modified = static_cast<std::uint32_t>(found.modified)};
}

StorageStatus FolderStorage::Remove(std::string_view path) noexcept {
  const std::lock_guard lock(mutex_);
  std::string hostPath;
  if (const StorageStatus status = Locate(path, hostPath); status != StorageStatus::kOk) {
    return status;
  }
  if (path.size() == 1 || IsOpen(path)) {
    return StorageStatus::kFailed;
  }
  host::Entry found;
  if (host::Describe(hostPath, found) != 0) {
    return FromErrno(errno);
  }
  const int result = found.isDirectory ? host::RemoveEmptyDirectory(hostPath) : host::RemoveFile(hostPath);
  if (result != 0) {
    // The directory is not empty.
    return errno == ENOTEMPTY || errno == EEXIST ? StorageStatus::kFailed : FromErrno(errno);
  }
  return StorageStatus::kOk;
}

StorageStatus FolderStorage::Rename(std::string_view from, std::string_view to) noexcept {
  const std::lock_guard lock(mutex_);
  std::string hostFrom;
  std::string hostTo;
  if (const StorageStatus status = Locate(from, hostFrom); status != StorageStatus::kOk) {
    return status;
  }
  if (const StorageStatus status = Locate(to, hostTo); status != StorageStatus::kOk) {
    return status;
  }
  if (from.size() == 1 || to.size() == 1 || IsOpen(from)) {
    return StorageStatus::kFailed;
  }
  host::Entry found;
  if (host::Describe(hostFrom, found) != 0) {
    return FromErrno(errno);
  }
  // The computer would replace the file at `to`, and a card would not.
  if (host::Describe(hostTo, found) == 0) {
    return StorageStatus::kExists;
  }
  return host::Rename(hostFrom, hostTo) == 0 ? StorageStatus::kOk : FromErrno(errno);
}

StorageStatus FolderStorage::MakeDirectory(std::string_view path) noexcept {
  const std::lock_guard lock(mutex_);
  std::string hostPath;
  if (const StorageStatus status = Locate(path, hostPath); status != StorageStatus::kOk) {
    return status;
  }
  if (path.size() == 1) {
    return StorageStatus::kExists;
  }
  return host::MakeDirectory(hostPath) == 0 ? StorageStatus::kOk : FromErrno(errno);
}

std::expected<core::DirectoryHandle, StorageStatus> FolderStorage::OpenDirectory(std::string_view path) noexcept {
  const std::lock_guard lock(mutex_);
  std::string hostPath;
  if (const StorageStatus status = Locate(path, hostPath); status != StorageStatus::kOk) {
    return std::unexpected(status);
  }
  std::size_t place = 0;
  while (place < listed_.size() && listed_[place] != nullptr) {
    ++place;
  }
  if (place == listed_.size() || OpenCount() >= kMaxOpen) {
    return std::unexpected(StorageStatus::kTooManyOpen);
  }
  std::unique_ptr<host::Listing> listing = host::Listing::Open(hostPath);
  if (listing == nullptr) {
    return std::unexpected(FromErrno(errno));  // Possibly because the path is a file.
  }
  listed_[place] = std::move(listing);
  return static_cast<core::DirectoryHandle>(place);
}

StorageStatus FolderStorage::NextInDirectory(core::DirectoryHandle directory, std::span<char> name, std::size_t& length,
                                             core::FileInfo& info) noexcept {
  length = 0;
  host::Listing* listing = nullptr;
  {
    const std::lock_guard lock(mutex_);
    if (directory >= 0 && static_cast<std::size_t>(directory) < listed_.size()) {
      listing = listed_[static_cast<std::size_t>(directory)].get();
    }
  }
  if (listing == nullptr) {
    return StorageStatus::kFailed;
  }
  // Each listing has one user, like an open file, so this does not need the
  // lock.
  std::string itemName;
  host::Entry found;
  while (listing->Next(itemName, found)) {
    // Skip "." and "..", and every other name that a card cannot hold.
    if (itemName.size() > name.size() || !core::IsStorageName(itemName)) {
      continue;
    }
    if (found.isDirectory) {
      info = {.size = 0, .isDirectory = true, .modified = static_cast<std::uint32_t>(found.modified)};
    } else if (found.isFile && found.size <= kLargestFile) {
      info = {.size = static_cast<std::uint32_t>(found.size),
              .isDirectory = false,
              .modified = static_cast<std::uint32_t>(found.modified)};
    } else {
      continue;  // Open() would reject it: a removed entry, a broken link, a special file, or too large a file.
    }
    std::memcpy(name.data(), itemName.data(), itemName.size());
    length = itemName.size();
    return StorageStatus::kOk;
  }
  return errno == 0 ? StorageStatus::kOk : StorageStatus::kFailed;
}

void FolderStorage::CloseDirectory(core::DirectoryHandle directory) noexcept {
  const std::lock_guard lock(mutex_);
  if (directory >= 0 && static_cast<std::size_t>(directory) < listed_.size()) {
    listed_[static_cast<std::size_t>(directory)].reset();
  }
}

}  // namespace bn::hw
