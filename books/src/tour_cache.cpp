#include "books/tour_cache.h"

#include <array>
#include <cstddef>
#include <expected>
#include <string>
#include <string_view>

#include "books/card_paths.h"
#include "core/storage.h"

namespace bn::reader {

namespace {

using core::StorageStatus;

// Returns whether `file` is a page index of the bundle (PageIndexPath()). After
// the bundle's name, it has the length of the spine and a layout key, in
// hexadecimal.
bool IsIndex(std::string_view file, std::string_view bundle) noexcept {
  if (!file.starts_with(bundle)) {
    return false;
  }
  file.remove_prefix(bundle.size());
  constexpr std::string_view kHex = "0123456789abcdef";
  return file.size() == 14 && file[0] == '.' && file[5] == '.' &&
         file.substr(1, 4).find_first_not_of(kHex) == std::string_view::npos &&
         file.substr(6).find_first_not_of(kHex) == std::string_view::npos;
}

StorageStatus RemoveIndexes(core::Storage& storage, std::string_view bundle) noexcept {
  // Lists the folder again after each removal, because Storage does not
  // guarantee a listing whose folder changes.
  for (;;) {
    const std::expected<core::DirectoryHandle, StorageStatus> opened = storage.OpenDirectory(kPageIndexFolder);
    if (!opened) {
      return opened.error() == StorageStatus::kNotFound ? StorageStatus::kOk : opened.error();
    }
    const core::DirectoryHandle directory = *opened;
    std::array<char, core::Storage::kMaxPath> name{};
    std::size_t length = 0;
    core::FileInfo info;
    StorageStatus status = StorageStatus::kOk;
    do {
      status = storage.NextInDirectory(directory, name, length, info);
    } while (status == StorageStatus::kOk && length != 0 &&
             (info.isDirectory || !IsIndex({name.data(), length}, bundle)));
    storage.CloseDirectory(directory);
    if (status != StorageStatus::kOk || length == 0) {
      return status;
    }
    status = storage.Remove(std::string(kPageIndexFolder) + "/" + std::string(name.data(), length));
    if (status != StorageStatus::kOk) {
      return status;
    }
  }
}

// Removes the file at `path`, if there is one.
StorageStatus RemoveFile(core::Storage& storage, const std::string& path) noexcept {
  const std::expected<core::FileInfo, StorageStatus> found = storage.Stat(path);
  if (!found) {
    return found.error() == StorageStatus::kNotFound ? StorageStatus::kOk : found.error();
  }
  return found->isDirectory ? StorageStatus::kFailed : storage.Remove(path);
}

StorageStatus ClearOne(core::Storage& storage, const std::string& path) noexcept {
  const std::string bundle = BundleName(path);
  if (const StorageStatus indexes = RemoveIndexes(storage, bundle); indexes != StorageStatus::kOk) {
    return indexes;
  }
  const std::string stored = std::string(kBundleFolder) + "/" + bundle;
  for (const std::string& file : {PicturesPath(kPicturesFolder, path), stored + ".toc", stored}) {
    if (const StorageStatus removed = RemoveFile(storage, file); removed != StorageStatus::kOk) {
      return removed;
    }
  }
  return StorageStatus::kOk;
}

}  // namespace

StorageStatus ClearTourCache(core::Storage& storage, std::string_view target) noexcept {
  const bool all = target == "ALL";
  constexpr std::string_view kBook = "BOOK ";
  if (!all) {
    if (!target.starts_with(kBook)) {
      return StorageStatus::kBadPath;
    }
    target.remove_prefix(kBook.size());
    if (!core::IsStorageName(target) || !IsBookName(target)) {
      return StorageStatus::kBadPath;
    }
  }

  const std::expected<core::DirectoryHandle, StorageStatus> opened = storage.OpenDirectory(kBooksFolder);
  if (!opened) {
    return opened.error();
  }
  const core::DirectoryHandle directory = *opened;
  StorageStatus status = StorageStatus::kOk;
  bool matched = false;
  while (status == StorageStatus::kOk) {
    std::array<char, core::Storage::kMaxPath> name{};
    std::size_t length = 0;
    core::FileInfo info;
    status = storage.NextInDirectory(directory, name, length, info);
    if (status != StorageStatus::kOk || length == 0) {
      break;
    }
    const std::string_view book(name.data(), length);
    if (info.isDirectory || !IsBookName(book) || (!all && book != target)) {
      continue;
    }
    matched = true;
    status = ClearOne(storage, std::string(kBooksFolder) + "/" + std::string(book));
    if (!all) {
      break;
    }
  }
  storage.CloseDirectory(directory);
  return status == StorageStatus::kOk && !matched ? StorageStatus::kNotFound : status;
}

}  // namespace bn::reader
