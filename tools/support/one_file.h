#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <string>
#include <string_view>
#include <utility>

#include "core/storage.h"
#include "desktop/host_files.h"

// For the desktop tools that read one file the way the firmware reads a
// file from its card.

namespace bn::tools {

// One file on the computer that stands in for a whole card: whatever path a
// caller requests, OneFile opens this file. It is for reading only.
class OneFile final : public core::Storage {
 public:
  explicit OneFile(std::string path) : path_(std::move(path)) {}

  OneFile(const OneFile&) = delete;
  OneFile& operator=(const OneFile&) = delete;
  ~OneFile() {
    if (descriptor_ >= 0) {
      hw::host::Close(descriptor_);
    }
  }

  // Opens the file. Once it has succeeded, a second call changes nothing, as
  // core::Storage asks of a card that still answers. The file stays open
  // only when Start() succeeds.
  [[nodiscard]] core::StorageStatus Start() noexcept override {
    if (descriptor_ >= 0) {
      return core::StorageStatus::kOk;
    }
    const int descriptor = hw::host::Open(path_, hw::host::OpenFor::kReading);
    if (descriptor < 0) {
      return core::StorageStatus::kNotFound;
    }
    hw::host::Entry info;
    core::StorageStatus status = core::StorageStatus::kOk;
    if (hw::host::Describe(descriptor, info) != 0 || !info.isFile) {
      status = core::StorageStatus::kNotFound;
    } else if (info.size > UINT32_MAX) {
      status = core::StorageStatus::kTooBig;
    }
    if (status != core::StorageStatus::kOk) {
      hw::host::Close(descriptor);
      return status;
    }
    descriptor_ = descriptor;
    size_ = static_cast<std::uint32_t>(info.size);
    modified_ = static_cast<std::uint32_t>(info.modified);
    return core::StorageStatus::kOk;
  }

  [[nodiscard]] std::expected<core::FileHandle, core::StorageStatus> Open(std::string_view /*path*/,
                                                                          core::OpenMode mode) noexcept override {
    if (descriptor_ < 0 || mode != core::OpenMode::kRead) {
      return std::unexpected(core::StorageStatus::kFailed);
    }
    return core::FileHandle{0};
  }
  void Close(core::FileHandle /*file*/) noexcept override {}

  [[nodiscard]] std::expected<std::uint32_t, core::StorageStatus> Size(core::FileHandle /*file*/) noexcept override {
    return size_;
  }

  [[nodiscard]] std::expected<std::size_t, core::StorageStatus> ReadAt(core::FileHandle /*file*/, std::uint32_t offset,
                                                                       std::span<std::uint8_t> dst) noexcept override {
    const std::int64_t got = hw::host::ReadAt(descriptor_, dst, offset);
    if (got < 0) {
      return std::unexpected(core::StorageStatus::kFailed);
    }
    const auto read = static_cast<std::size_t>(got);
    ++reads_;
    readBytes_ += read;
    return read;
  }

  // How many reads callers have requested, and how many bytes they returned:
  // what a device would count as reads of its card.
  std::uint32_t Reads() const noexcept { return reads_; }
  std::uint64_t ReadBytes() const noexcept { return readBytes_; }
  // When the file was last written, in seconds, as a folder that stands in
  // for a card reports it.
  std::uint32_t Modified() const noexcept { return modified_; }

  // Nothing here changes anything.
  [[nodiscard]] core::StorageStatus WriteAt(core::FileHandle /*file*/, std::uint32_t /*offset*/,
                                            std::span<const std::uint8_t> /*src*/) noexcept override {
    return core::StorageStatus::kFailed;
  }
  [[nodiscard]] core::StorageStatus Sync(core::FileHandle /*file*/) noexcept override {
    return core::StorageStatus::kFailed;
  }
  [[nodiscard]] std::expected<core::FileInfo, core::StorageStatus> Stat(std::string_view /*path*/) noexcept override {
    return std::unexpected(core::StorageStatus::kFailed);
  }
  [[nodiscard]] core::StorageStatus Remove(std::string_view /*path*/) noexcept override {
    return core::StorageStatus::kFailed;
  }
  [[nodiscard]] core::StorageStatus Rename(std::string_view /*from*/, std::string_view /*to*/) noexcept override {
    return core::StorageStatus::kFailed;
  }
  [[nodiscard]] core::StorageStatus MakeDirectory(std::string_view /*path*/) noexcept override {
    return core::StorageStatus::kFailed;
  }
  // There is nothing here to list.
  [[nodiscard]] std::expected<core::DirectoryHandle, core::StorageStatus> OpenDirectory(
      std::string_view /*path*/) noexcept override {
    return std::unexpected(core::StorageStatus::kFailed);
  }
  [[nodiscard]] core::StorageStatus NextInDirectory(core::DirectoryHandle /*directory*/, std::span<char> /*name*/,
                                                    std::size_t& /*length*/,
                                                    core::FileInfo& /*info*/) noexcept override {
    return core::StorageStatus::kFailed;
  }
  void CloseDirectory(core::DirectoryHandle /*directory*/) noexcept override {}

 private:
  std::string path_;
  int descriptor_ = -1;
  std::uint32_t size_ = 0;
  std::uint32_t modified_ = 0;
  std::uint32_t reads_ = 0;
  std::uint64_t readBytes_ = 0;
};

// One file on the computer that a tool creates or changes: whatever path a
// caller requests, OneNewFile opens this file. When a caller opens it to
// create it, the file starts new and empty; when a caller opens it to change
// it, the file keeps its contents. The caller can then write the file and
// read it back.
class OneNewFile final : public core::Storage {
 public:
  explicit OneNewFile(std::string path) : path_(std::move(path)) {}
  OneNewFile(const OneNewFile&) = delete;
  OneNewFile& operator=(const OneNewFile&) = delete;
  ~OneNewFile() {
    if (descriptor_ >= 0) {
      hw::host::Close(descriptor_);
    }
  }

  [[nodiscard]] core::StorageStatus Start() noexcept override { return core::StorageStatus::kOk; }

  [[nodiscard]] std::expected<core::FileHandle, core::StorageStatus> Open(std::string_view /*path*/,
                                                                          core::OpenMode mode) noexcept override {
    if (descriptor_ >= 0 || mode == core::OpenMode::kRead) {
      return std::unexpected(core::StorageStatus::kFailed);
    }
    descriptor_ = hw::host::Open(
        path_, mode == core::OpenMode::kCreate ? hw::host::OpenFor::kMaking : hw::host::OpenFor::kChanging);
    if (descriptor_ < 0) {
      return std::unexpected(core::StorageStatus::kNotFound);
    }
    return core::FileHandle{0};
  }

  void Close(core::FileHandle /*file*/) noexcept override {
    if (descriptor_ >= 0) {
      hw::host::Close(descriptor_);
      descriptor_ = -1;
    }
  }

  [[nodiscard]] std::expected<std::uint32_t, core::StorageStatus> Size(core::FileHandle /*file*/) noexcept override {
    hw::host::Entry info;
    if (descriptor_ < 0 || hw::host::Describe(descriptor_, info) != 0) {
      return std::unexpected(core::StorageStatus::kFailed);
    }
    return static_cast<std::uint32_t>(info.size);
  }

  [[nodiscard]] std::expected<std::size_t, core::StorageStatus> ReadAt(core::FileHandle /*file*/, std::uint32_t offset,
                                                                       std::span<std::uint8_t> dst) noexcept override {
    if (descriptor_ < 0) {
      return std::unexpected(core::StorageStatus::kFailed);
    }
    const std::int64_t got = hw::host::ReadAt(descriptor_, dst, offset);
    if (got < 0) {
      return std::unexpected(core::StorageStatus::kFailed);
    }
    return static_cast<std::size_t>(got);
  }

  [[nodiscard]] core::StorageStatus WriteAt(core::FileHandle /*file*/, std::uint32_t offset,
                                            std::span<const std::uint8_t> src) noexcept override {
    return descriptor_ >= 0 && hw::host::WriteAt(descriptor_, src, offset) == 0 ? core::StorageStatus::kOk
                                                                                : core::StorageStatus::kFailed;
  }

  [[nodiscard]] core::StorageStatus Sync(core::FileHandle /*file*/) noexcept override {
    return descriptor_ >= 0 && hw::host::Sync(descriptor_) == 0 ? core::StorageStatus::kOk
                                                                : core::StorageStatus::kFailed;
  }

  // Nothing else is available.
  [[nodiscard]] std::expected<core::FileInfo, core::StorageStatus> Stat(std::string_view /*path*/) noexcept override {
    return std::unexpected(core::StorageStatus::kFailed);
  }
  [[nodiscard]] core::StorageStatus Remove(std::string_view /*path*/) noexcept override {
    return core::StorageStatus::kFailed;
  }
  [[nodiscard]] core::StorageStatus Rename(std::string_view /*from*/, std::string_view /*to*/) noexcept override {
    return core::StorageStatus::kFailed;
  }
  [[nodiscard]] core::StorageStatus MakeDirectory(std::string_view /*path*/) noexcept override {
    return core::StorageStatus::kFailed;
  }
  [[nodiscard]] std::expected<core::DirectoryHandle, core::StorageStatus> OpenDirectory(
      std::string_view /*path*/) noexcept override {
    return std::unexpected(core::StorageStatus::kFailed);
  }
  [[nodiscard]] core::StorageStatus NextInDirectory(core::DirectoryHandle /*directory*/, std::span<char> /*name*/,
                                                    std::size_t& /*length*/,
                                                    core::FileInfo& /*info*/) noexcept override {
    return core::StorageStatus::kFailed;
  }
  void CloseDirectory(core::DirectoryHandle /*directory*/) noexcept override {}

 private:
  std::string path_;
  int descriptor_ = -1;
};

}  // namespace bn::tools
