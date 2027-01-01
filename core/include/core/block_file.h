#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "core/byte_source.h"
#include "core/storage.h"

namespace bn::core {

// An open file with a position, a known size, and a buffer. Use it to read and
// write files on the storage (docs/storage.md).
//
// An SD card is slow to start a read and fast to continue one. So BlockFile
// reads whole blocks, each as large as the buffer, at offsets that are
// multiples of that size, and serves small reads from the buffer. A read of at
// least one block that starts on a block boundary goes directly into the
// caller's memory. A 4096-byte buffer suits a card. The caller provides the
// buffer, one for each file, and keeps it alive as long as this object.
//
// BlockFile does not buffer writes, so write in pieces of a sensible size.
// Written data is safe only after Sync() returns true. A write discards the
// buffered block only if it changes bytes of that block.
//
// After a failed write or sync, storage may reject every later call until the
// file is opened again (core/storage.h). BlockFile does not open the file again
// by itself: to retry, check Failed(), and call Reopen() first.
//
// BlockFile counts its calls to storage in the metrics (sd_reads, sd_writes,
// ...). It also counts seeks (sd_seeks), which take a card longer. A seek is a
// read or a write that does not start where the previous read or write of the
// same file ended.
//
// Used by one task at a time.
class BlockFile final : public ByteSource {
 public:
  explicit BlockFile(std::span<std::uint8_t> buffer) noexcept : buffer_(buffer) {}

  BlockFile(const BlockFile&) = delete;
  BlockFile& operator=(const BlockFile&) = delete;
  ~BlockFile() { Close(); }

  // Opens `path`, and closes the file that was open before. The position is
  // then the start of the file.
  [[nodiscard]] StorageStatus Open(Storage& storage, std::string_view path, OpenMode mode) noexcept;
  // Closes the file and opens it again, after storage failed a call on it.
  // `path` is the path that Open() received. Reopen() keeps the contents of the
  // file, even if Open() created it. The position is then the start of the
  // file, and the size is the one that storage reports, because data written
  // since the last successful Sync() may be lost. FailedReads() keeps its
  // count, so that other code that reads through this object still learns of a
  // failed read. If storage cannot open the file, the file stays closed and
  // Failed() stays true, and the caller can try again later.
  [[nodiscard]] StorageStatus Reopen(Storage& storage, std::string_view path) noexcept;
  void Close() noexcept;
  bool IsOpen() const noexcept { return file_ != kNoFile; }

  std::uint32_t Size() const noexcept { return size_; }
  std::uint32_t Position() const noexcept { return position_; }
  std::uint32_t Remaining() const noexcept { return size_ - position_; }

  // Moves to `position`, without a call to storage. Returns false, and leaves
  // the position unchanged, if `position` is past the end of the file.
  [[nodiscard]] bool Seek(std::uint32_t position) noexcept;

  // Reads from the position and advances it. Fills `dst` unless the file ends
  // first. Returns the number of bytes read, 0 at the end of the file, and
  // kError if storage failed (LastStatus()).
  [[nodiscard]] std::ptrdiff_t Read(std::span<std::uint8_t> dst) noexcept override;

  // Reads exactly dst.size() bytes from the position. Returns false if storage
  // failed or the file ended first. The position is then where reading stopped.
  [[nodiscard]] bool ReadExactly(std::span<std::uint8_t> dst) noexcept;

  // Moves to `offset`, and then reads like ReadExactly().
  [[nodiscard]] bool ReadAt(std::uint32_t offset, std::span<std::uint8_t> dst) noexcept;

  // Returns the bytes at `offset` without seeking or reading storage.
  // An empty span means a cache miss. Use the view before the next
  // read, write, or close.
  std::span<const std::uint8_t> BufferedAt(std::uint32_t offset) const noexcept {
    if (offset < bufferStart_ || offset - bufferStart_ >= bufferLength_) {
      return {};
    }
    return buffer_.first(bufferLength_).subspan(offset - bufferStart_);
  }

  // Writes all of `src` at the position and advances it. It overwrites existing
  // bytes, and extends the file if necessary. The file must have been opened
  // with kCreate or kUpdate.
  [[nodiscard]] bool Write(std::span<const std::uint8_t> src) noexcept;

  // Returns true once all written data is safely on the card.
  [[nodiscard]] bool Sync() noexcept;

  // Returns the status of the last call that failed, or kOk if no call has
  // failed since the file was opened.
  StorageStatus LastStatus() const noexcept { return lastStatus_; }

  // Returns whether storage has failed a read, a write, or a sync since the
  // file was last opened. After a failed write or sync, call Reopen() before
  // you retry.
  bool Failed() const noexcept { return failed_; }

  // Returns how many reads storage has failed since Open() opened the file. The
  // count does not include a read that ended early because the file is shorter
  // than the caller expected. So a caller can distinguish a card that fails
  // from a file that is damaged.
  std::uint32_t FailedReads() const noexcept { return failedReads_; }

 private:
  // Reads from storage once, and counts the read.
  bool Load(std::uint32_t offset, std::span<std::uint8_t> dst, std::size_t& read) noexcept;
  bool Fail(StorageStatus status) noexcept;

  std::span<std::uint8_t> buffer_;
  Storage* storage_ = nullptr;
  FileHandle file_ = kNoFile;
  OpenMode mode_ = OpenMode::kRead;
  std::uint32_t size_ = 0;
  std::uint32_t position_ = 0;
  // The buffer holds bufferLength_ bytes of the file, from offset bufferStart_.
  std::uint32_t bufferStart_ = 0;
  std::uint32_t bufferLength_ = 0;
  // The offset at which the last read or write of storage ended.
  std::uint32_t storageEnd_ = 0;
  StorageStatus lastStatus_ = StorageStatus::kOk;
  bool failed_ = false;
  std::uint32_t failedReads_ = 0;
};

}  // namespace bn::core
