#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <string_view>

#include "core/storage.h"
#include "desktop/host_files.h"

// The desktop's replacement for the SD card.

namespace bn::hw {

// Storage in a folder of the computer's file system. The folder represents the
// card, and "/books/a" is the file books/a in it.
//
// It follows the limits of a card where that is easy, so that code that works
// here also works on a device. It rejects the paths that a card rejects, and
// allows only as many open files and directory listings as a card does. A file
// has one writer or any number of readers. Remove() and Rename() fail for an
// open file, and Rename() does not replace a file.
//
// It is more lenient than a card in two ways. It distinguishes upper and lower
// case, unless the computer's file system does not. An open file also continues
// to work after a call on it has failed (core/storage.h).
class FolderStorage final : public core::Storage {
 public:
  // The same limit as on a device.
  static constexpr std::size_t kMaxOpenFiles = kMaxOpen;

  // `folder` must exist when the caller calls Start(). Otherwise, Start() fails
  // as it does without a card.
  explicit FolderStorage(std::string folder);

  FolderStorage(const FolderStorage&) = delete;
  FolderStorage& operator=(const FolderStorage&) = delete;
  ~FolderStorage();

  [[nodiscard]] core::StorageStatus Start() noexcept override;
  [[nodiscard]] std::expected<core::FileHandle, core::StorageStatus> Open(std::string_view path,
                                                                          core::OpenMode mode) noexcept override;
  void Close(core::FileHandle file) noexcept override;
  [[nodiscard]] std::expected<std::uint32_t, core::StorageStatus> Size(core::FileHandle file) noexcept override;
  [[nodiscard]] std::expected<std::size_t, core::StorageStatus> ReadAt(core::FileHandle file, std::uint32_t offset,
                                                                       std::span<std::uint8_t> dst) noexcept override;
  [[nodiscard]] core::StorageStatus WriteAt(core::FileHandle file, std::uint32_t offset,
                                            std::span<const std::uint8_t> src) noexcept override;
  [[nodiscard]] core::StorageStatus Sync(core::FileHandle file) noexcept override;
  [[nodiscard]] std::expected<core::FileInfo, core::StorageStatus> Stat(std::string_view path) noexcept override;
  [[nodiscard]] core::StorageStatus Remove(std::string_view path) noexcept override;
  [[nodiscard]] core::StorageStatus Rename(std::string_view from, std::string_view to) noexcept override;
  [[nodiscard]] core::StorageStatus MakeDirectory(std::string_view path) noexcept override;
  [[nodiscard]] std::expected<core::DirectoryHandle, core::StorageStatus> OpenDirectory(
      std::string_view path) noexcept override;
  [[nodiscard]] core::StorageStatus NextInDirectory(core::DirectoryHandle directory, std::span<char> name,
                                                    std::size_t& length, core::FileInfo& info) noexcept override;
  void CloseDirectory(core::DirectoryHandle directory) noexcept override;

 private:
  struct OpenFile {
    int descriptor = -1;  // -1: this slot is free.
    bool writable = false;
    std::string path;  // The path as Open() received it, so that Remove() and Rename() can reject it.
  };

  // Checks that the storage has started and that `path` is acceptable, and sets
  // `hostPath` to the path in the computer's file system.
  core::StorageStatus Locate(std::string_view path, std::string& hostPath) const;
  // Returns the open file of the handle `file`, or null. The caller must hold
  // the lock.
  OpenFile* Find(core::FileHandle file) noexcept;
  bool IsOpen(std::string_view path) const;
  bool IsOpenForWriting(std::string_view path) const;
  // Returns the number of open files and directory listings. The caller must
  // hold the lock.
  std::size_t OpenCount() const noexcept;

  const std::string folder_;
  mutable std::mutex mutex_;  // Guards everything below.
  bool started_ = false;
  std::array<OpenFile, kMaxOpenFiles> open_;
  std::array<std::unique_ptr<host::Listing>, kMaxListed> listed_;  // Null: this slot is free.
};

}  // namespace bn::hw
