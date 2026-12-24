#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "core/byte_source.h"
#include "core/storage.h"

namespace bn::core {

// One open file, with a current position, a known size and its own buffer.
//
// An SD card is slow to start a read and fast to continue one, so it works
// best with as few reads as possible, each of whole blocks at an offset that
// is a multiple of the block size. BlockFile reads one buffer's size at a
// time, at offsets that are multiples of that size, and serves small reads
// from the buffer. A read that starts on a block boundary and is at least
// one block long goes directly into the caller's memory. A 4096-byte buffer
// suits a card. The caller owns the buffer because it is too big for a
// stack: give each file its own buffer, from an arena or static storage, and
// keep it alive as long as the file.
//
// Writes are not buffered: each write goes to storage when it is made, so
// write in pieces of a sensible size. No written data is safe until Sync()
// reports success.
//
// BlockFile counts every read and write of storage that it makes (sd_reads,
// sd_read_bytes, sd_writes, sd_write_bytes, sd_syncs). It also counts every
// read or write that did not start where the previous one on this file
// ended (sd_seeks), because on a card such an access costs more than the
// others.
//
// Once storage has failed a call on the open file, it may refuse every later
// one until the file is opened again (core/storage.h). BlockFile does not
// open it again by itself: code that tries again looks at Failed(), and calls
// Reopen() first.
//
// Used by one task at a time.
class BlockFile final : public ByteSource {
 public:
  explicit BlockFile(std::span<std::uint8_t> buffer) noexcept : buffer_(buffer) {}

  BlockFile(const BlockFile&) = delete;
  BlockFile& operator=(const BlockFile&) = delete;
  ~BlockFile() { Close(); }

  // Opens `path`, closing whatever was open before. The position is the
  // start of the file.
  [[nodiscard]] StorageStatus Open(Storage& storage, std::string_view path, OpenMode mode) noexcept;
  // Closes the file and opens it again after storage failed a call on it.
  // `path` is the path that Open() was given. The file is opened for what it
  // was open for, and keeps its contents even where Open() created it. The
  // position is then the start of the file, and the size is the one that
  // storage reports: anything written since the last successful Sync() may be
  // lost. FailedReads() keeps its count, so that whatever else reads through
  // this object still learns that a read failed. If storage cannot open the
  // file, it stays closed and Failed(), and the caller can try again later.
  [[nodiscard]] StorageStatus Reopen(Storage& storage, std::string_view path) noexcept;
  void Close() noexcept;
  bool IsOpen() const noexcept { return file_ != kNoFile; }

  std::uint32_t Size() const noexcept { return size_; }
  std::uint32_t Position() const noexcept { return position_; }
  std::uint32_t Remaining() const noexcept { return size_ - position_; }

  // Moves to `position`, which may be anywhere up to the end of the file.
  // Seeking costs nothing by itself. Returns false, and leaves the position
  // unchanged, if `position` is past the end.
  [[nodiscard]] bool Seek(std::uint32_t position) noexcept;

  // Reads from the position and advances it. Fills `dst` unless the file
  // ends first. Returns the number of bytes read, 0 at the end of the file,
  // and kError if storage failed (LastStatus() reports how).
  [[nodiscard]] std::ptrdiff_t Read(std::span<std::uint8_t> dst) noexcept override;

  // Reads exactly dst.size() bytes from the position. Returns false if
  // storage failed or the file ended first; the position is then where
  // reading stopped.
  [[nodiscard]] bool ReadExactly(std::span<std::uint8_t> dst) noexcept;

  // The same, from `offset`: Seek() and ReadExactly() in one.
  [[nodiscard]] bool ReadAt(std::uint32_t offset, std::span<std::uint8_t> dst) noexcept;

  // Writes all of `src` at the position and advances it, overwriting the
  // existing bytes and extending the file past its end where needed. Only
  // for a file opened with kCreate or kUpdate.
  [[nodiscard]] bool Write(std::span<const std::uint8_t> src) noexcept;

  // Returns once everything written is safely on the card.
  [[nodiscard]] bool Sync() noexcept;

  // The status of the last call that reported failure, or kOk if no call
  // has failed since the file was opened.
  StorageStatus LastStatus() const noexcept { return lastStatus_; }

  // Whether storage has failed a read, a write or a sync since the file was
  // last opened, so that the next try needs Reopen() first.
  bool Failed() const noexcept { return failed_; }

  // Whether storage has lost this file, which was open for reading, because the
  // card rejected a write to another one (core/storage.h). The next read would
  // fail, so whoever is about to read calls Reopen() first. It reads nothing
  // from the card. Always false for a file open for writing: its writer must
  // learn of the loss from its own next call, because what it wrote since its
  // last Sync() may be gone.
  bool Lost() const noexcept;

  // How many reads storage has failed since Open() opened the file. A read
  // that ends early because the file is shorter than the caller expected is
  // not counted, so a change in this count means that the card failed, and not
  // that the file is damaged.
  std::uint32_t FailedReads() const noexcept { return failedReads_; }

 private:
  // Makes one read of storage and counts it.
  bool Load(std::uint32_t offset, std::span<std::uint8_t> dst, std::size_t& read) noexcept;
  bool Fail(StorageStatus status) noexcept;

  std::span<std::uint8_t> buffer_;
  Storage* storage_ = nullptr;
  FileHandle file_ = kNoFile;
  OpenMode mode_ = OpenMode::kRead;
  std::uint32_t size_ = 0;
  std::uint32_t position_ = 0;
  // The buffer holds bufferLength_ bytes of the file, starting at
  // bufferStart_.
  std::uint32_t bufferStart_ = 0;
  std::uint32_t bufferLength_ = 0;
  // Where the last read or write of storage ended.
  std::uint32_t storageEnd_ = 0;
  StorageStatus lastStatus_ = StorageStatus::kOk;
  bool failed_ = false;
  std::uint32_t failedReads_ = 0;
};

}  // namespace bn::core
