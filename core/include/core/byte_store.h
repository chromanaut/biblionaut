#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include "core/byte_source.h"
#include "core/storage.h"

namespace bn::core {

// Bytes that a caller can read at any offset, in any order, and repeatedly,
// such as a file on the card or a block of memory. Use a ByteSource
// (core/byte_source.h) for code that reads its input once, from start to end.
class ByteStore {
 public:
  static constexpr std::ptrdiff_t kError = -1;

  // Reads up to dst.size() bytes, starting at `offset`. Returns the number of
  // bytes read, which is smaller than requested only if the bytes end first.
  // Returns 0 at or past the end, or if dst is empty, and kError if the read
  // failed.
  [[nodiscard]] virtual std::ptrdiff_t ReadAt(std::uint32_t offset, std::span<std::uint8_t> dst) noexcept = 0;

 protected:
  ~ByteStore() = default;  // Never destroyed through the interface.
};

// A ByteStore over memory that the caller keeps alive.
class MemoryByteStore final : public ByteStore {
 public:
  explicit MemoryByteStore(std::span<const std::uint8_t> data) noexcept : data_(data) {}

  [[nodiscard]] std::ptrdiff_t ReadAt(std::uint32_t offset, std::span<std::uint8_t> dst) noexcept override;

 private:
  std::span<const std::uint8_t> data_;
};

// A ByteStore over an open file. The caller keeps the file open, and closes it.
// Each ReadAt() is one read of the storage, without a buffer, so a caller
// should read whole sectors if it can.
class FileByteStore final : public ByteStore {
 public:
  FileByteStore(Storage& storage, FileHandle file) noexcept : storage_(storage), file_(file) {}

  [[nodiscard]] std::ptrdiff_t ReadAt(std::uint32_t offset, std::span<std::uint8_t> dst) noexcept override;

  std::uint32_t Reads() const noexcept { return reads_; }
  std::uint64_t BytesRead() const noexcept { return bytesRead_; }

 private:
  Storage& storage_;
  FileHandle file_;
  std::uint32_t reads_ = 0;
  std::uint64_t bytesRead_ = 0;
};

// Reads a ByteStore from start to end, as a ByteSource. Begin() sets the store,
// which the caller keeps alive, and returns to its start. Until then, Read()
// returns kError.
class ByteStoreSource final : public ByteSource {
 public:
  ByteStoreSource() noexcept = default;

  void Begin(ByteStore& store) noexcept {
    store_ = &store;
    offset_ = 0;
  }

  [[nodiscard]] std::ptrdiff_t Read(std::span<std::uint8_t> dst) noexcept override;

 private:
  ByteStore* store_ = nullptr;
  std::uint32_t offset_ = 0;
};

}  // namespace bn::core
