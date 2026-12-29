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

// The desktop's stand-in for the SD card.

namespace bn::hw {

// Storage kept in a folder of the computer's own file system: the folder
// is the card, and "/books/a" is the file books/a inside it.
//
// It behaves as a card does where that is cheap to do, so that what works
// here works on a device. It rejects the same paths, it allows only as many
// open files and directory listings at once, a file has one writer or any
// number of readers, it cannot remove or rename an open file, and a rename
// does not replace a file. Where it does not behave the same, it is more
// forgiving: upper and lower case are different names here unless the
// computer's file system treats them as the same, and an open file goes on
// working after a call on it that failed (core/storage.h).
class FolderStorage final : public core::Storage {
 public:
  // As many as a device allows.
  static constexpr std::size_t kMaxOpenFiles = kMaxOpen;

  // `folder` must exist by the time Start() is called. Until it exists, this
  // storage acts as a device with no card in it.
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
    std::string path;  // The path as it was opened, so that Remove() and Rename() can reject it.
  };

  // Checks that storage is started and that `path` is acceptable, and returns
  // the path in the computer's file system in `hostPath`.
  core::StorageStatus Locate(std::string_view path, std::string& hostPath) const;
  // Returns the open file that `file` names, or null. The caller must hold
  // the lock.
  OpenFile* Find(core::FileHandle file) noexcept;
  bool IsOpen(std::string_view path) const;
  bool IsOpenForWriting(std::string_view path) const;
  // The number of open files plus directories being listed. The caller must
  // hold the lock.
  std::size_t OpenCount() const noexcept;

  const std::string folder_;
  mutable std::mutex mutex_;  // Guards everything below.
  bool started_ = false;
  std::array<OpenFile, kMaxOpenFiles> open_;
  std::array<std::unique_ptr<host::Listing>, kMaxListed> listed_;  // Null: this slot is free.
};

}  // namespace bn::hw
