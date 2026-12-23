#include "reader/tour_cache.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <new>
#include <string>
#include <string_view>

#include "core/block_file.h"
#include "draw/picture_cache.h"
#include "epub/zip.h"
#include "reader/card_paths.h"

namespace bn::reader {

namespace {

using core::StorageStatus;

// The part after the bundle name is a spine length and a layout key.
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
  // Restart after each removal. Storage does not promise a stable listing
  // when its directory changes.
  for (;;) {
    core::DirectoryHandle directory = core::kNoDirectory;
    const StorageStatus opened = storage.OpenDirectory(kPageIndexFolder, directory);
    if (opened != StorageStatus::kOk) {
      return opened == StorageStatus::kNotFound ? StorageStatus::kOk : opened;
    }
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

// Recompute the picture identity from the EPUB even if its bundle is
// missing or out of date. The viewer shares pictures across identical copies.
struct Scratch {
  alignas(4) std::array<std::uint8_t, 4096> block{};
  alignas(4) std::array<std::uint8_t, 4096> page{};
};

StorageStatus ClearOne(core::Storage& storage, Scratch& scratch, const std::string& path) noexcept {
  core::BlockFile file(scratch.block);
  if (const StorageStatus opened = file.Open(storage, path, core::OpenMode::kRead); opened != StorageStatus::kOk) {
    return opened;
  }
  epub::ZipArchive archive;
  if (archive.Open(file) != epub::ZipStatus::kOk) {
    return StorageStatus::kFailed;
  }
  epub::ZipDirectorySum sum;
  sum.Begin(archive, file, scratch.page);
  while (sum.Step()) {
  }
  file.Close();
  if (sum.Status() != epub::ZipStatus::kOk) {
    return StorageStatus::kFailed;
  }

  // PagePictures puts the directory checksum above the ZIP entry offset.
  const std::uint64_t first = std::uint64_t{sum.Checksum()} << 32U;
  draw::PictureCache pictures(storage, kPictureCacheFolder);
  pictures.GatherIn(scratch.page);
  if (pictures.DiscardSources(first, first | 0xFFFFFFFFULL) != draw::PictureCacheStatus::kOk) {
    return StorageStatus::kFailed;
  }
  const std::string bundle = BundleName(path);
  if (const StorageStatus indexes = RemoveIndexes(storage, bundle); indexes != StorageStatus::kOk) {
    return indexes;
  }
  const std::string stored = std::string(kBundleFolder) + "/" + bundle;
  core::FileInfo info;
  const auto hints = stored + ".toc";
  const auto cached = storage.Stat(hints, info);
  if (cached == StorageStatus::kOk) {
    if (info.isDirectory || storage.Remove(hints) != StorageStatus::kOk) {
      return StorageStatus::kFailed;
    }
  } else if (cached != StorageStatus::kNotFound) {
    return cached;
  }
  const StorageStatus found = storage.Stat(stored, info);
  if (found != StorageStatus::kOk) {
    return found == StorageStatus::kNotFound ? StorageStatus::kOk : found;
  }
  return info.isDirectory ? StorageStatus::kFailed : storage.Remove(stored);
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

  std::unique_ptr<Scratch> scratch(new (std::nothrow) Scratch());
  if (!scratch) {
    return StorageStatus::kFailed;
  }
  core::DirectoryHandle directory = core::kNoDirectory;
  StorageStatus status = storage.OpenDirectory(kBooksFolder, directory);
  if (status != StorageStatus::kOk) {
    return status;
  }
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
    status = ClearOne(storage, *scratch, std::string(kBooksFolder) + "/" + std::string(book));
    if (!all) {
      break;
    }
  }
  storage.CloseDirectory(directory);
  return status == StorageStatus::kOk && !matched ? StorageStatus::kNotFound : status;
}

}  // namespace bn::reader
