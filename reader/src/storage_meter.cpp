#include "reader/storage_meter.h"

#include <algorithm>
#include <expected>

namespace bn::reader {

using core::StorageStatus;

namespace {

// Adds the time from its construction to its destruction to `total`.
class Stopwatch {
 public:
  Stopwatch(core::Clock& clock, std::uint64_t& total) noexcept : clock_(clock), total_(total), began_(clock.NowUs()) {}
  ~Stopwatch() { total_ += clock_.NowUs() - began_; }

  Stopwatch(const Stopwatch&) = delete;
  Stopwatch& operator=(const Stopwatch&) = delete;

 private:
  core::Clock& clock_;
  std::uint64_t& total_;
  std::uint64_t began_;
};

}  // namespace

StorageStatus StorageMeter::Start() noexcept {
  const Stopwatch timed(clock_, counts_.timeUs);
  return storage_.Start();
}

std::expected<core::FileHandle, StorageStatus> StorageMeter::Open(std::string_view path, core::OpenMode mode) noexcept {
  const std::uint64_t began = clock_.NowUs();
  const std::expected<core::FileHandle, StorageStatus> file = storage_.Open(path, mode);
  const std::uint64_t took = clock_.NowUs() - began;
  counts_.timeUs += took;
  ++counts_.opens;
  counts_.openUs += took;
  longestOpenUs_ = std::max(longestOpenUs_, took);
  return file;
}

void StorageMeter::Close(core::FileHandle file) noexcept { storage_.Close(file); }

std::expected<std::uint32_t, StorageStatus> StorageMeter::Size(core::FileHandle file) noexcept {
  const Stopwatch timed(clock_, counts_.timeUs);
  return storage_.Size(file);
}

std::expected<std::size_t, StorageStatus> StorageMeter::ReadAt(core::FileHandle file, std::uint32_t offset,
                                                               std::span<std::uint8_t> dst) noexcept {
  const Stopwatch timed(clock_, counts_.timeUs);
  const std::expected<std::size_t, StorageStatus> read = storage_.ReadAt(file, offset, dst);
  ++counts_.reads;
  counts_.readBytes += read.value_or(0);
  return read;
}

StorageStatus StorageMeter::WriteAt(core::FileHandle file, std::uint32_t offset,
                                    std::span<const std::uint8_t> src) noexcept {
  const Stopwatch timed(clock_, counts_.writeUs);
  ++counts_.writes;
  counts_.writeBytes += src.size();
  return storage_.WriteAt(file, offset, src);
}

StorageStatus StorageMeter::Sync(core::FileHandle file) noexcept {
  const Stopwatch timed(clock_, counts_.syncUs);
  ++counts_.syncs;
  return storage_.Sync(file);
}

std::expected<core::FileInfo, StorageStatus> StorageMeter::Stat(std::string_view path) noexcept {
  const Stopwatch timed(clock_, counts_.timeUs);
  return storage_.Stat(path);
}

StorageStatus StorageMeter::Remove(std::string_view path) noexcept { return storage_.Remove(path); }

StorageStatus StorageMeter::Rename(std::string_view from, std::string_view to) noexcept {
  return storage_.Rename(from, to);
}

StorageStatus StorageMeter::MakeDirectory(std::string_view path) noexcept { return storage_.MakeDirectory(path); }

std::expected<core::DirectoryHandle, StorageStatus> StorageMeter::OpenDirectory(std::string_view path) noexcept {
  const Stopwatch timed(clock_, counts_.timeUs);
  return storage_.OpenDirectory(path);
}

StorageStatus StorageMeter::NextInDirectory(core::DirectoryHandle directory, std::span<char> name, std::size_t& length,
                                            core::FileInfo& info) noexcept {
  const Stopwatch timed(clock_, counts_.timeUs);
  return storage_.NextInDirectory(directory, name, length, info);
}

void StorageMeter::CloseDirectory(core::DirectoryHandle directory) noexcept { storage_.CloseDirectory(directory); }

}  // namespace bn::reader
