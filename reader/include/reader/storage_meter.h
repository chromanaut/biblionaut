#pragma once

#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <string_view>

#include "core/clock.h"
#include "core/storage.h"

namespace bn::reader {

// Storage that passes every call on to another Storage, and counts the
// reads and the time spent inside it. A device check reads its card
// through it, to report the card's share of the check's time. It counts
// writes and syncs separately, and leaves their time out of the time of
// the rest, so that a check that writes can report what reading cost it
// and what writing did. It passes on removing, renaming and making a
// directory, and does not count them.
class StorageMeter final : public core::Storage {
 public:
  StorageMeter(core::Storage& storage, core::Clock& clock) noexcept : storage_(storage), clock_(clock) {}

  struct Counts {
    std::uint32_t reads = 0;
    std::uint64_t readBytes = 0;
    std::uint64_t timeUs = 0;  // Inside storage, for everything but writes and syncs.
    std::uint32_t opens = 0;   // Files opened,
    std::uint64_t openUs = 0;  // and the time that took, which is in `timeUs` as well.
    std::uint32_t writes = 0;
    std::uint64_t writeBytes = 0;
    std::uint64_t writeUs = 0;  // Inside storage, writing.
    std::uint32_t syncs = 0;
    std::uint64_t syncUs = 0;  // Inside storage, syncing.
  };
  const Counts& Now() const noexcept { return counts_; }
  // The longest time that a single opening of a file has taken since the
  // last call.
  std::uint64_t TakeLongestOpenUs() noexcept {
    const std::uint64_t longest = longestOpenUs_;
    longestOpenUs_ = 0;
    return longest;
  }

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
  core::Storage& storage_;
  core::Clock& clock_;
  Counts counts_;
  std::uint64_t longestOpenUs_ = 0;
};

}  // namespace bn::reader
