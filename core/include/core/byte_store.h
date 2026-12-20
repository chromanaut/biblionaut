#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include "core/byte_source.h"
#include "core/storage.h"

namespace bn::core {

// Bytes that a caller reads at any place, in any order: a file on the card,
// a block of memory. A ByteSource (core/byte_source.h) yields its bytes once,
// from first to last; code that must read several places of the same bytes
// in turn reads them through this.
class ByteStore {
 public:
  static constexpr std::ptrdiff_t kError = -1;

  // Reads up to dst.size() bytes, starting `offset` bytes in. Returns how
  // many it read: fewer than requested only where the bytes end, 0 at or
  // past their end (or when dst is empty), and kError if the read failed.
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

// A ByteStore over an open file, which the caller keeps open and closes.
// Each ReadAt() is one read of the storage, with no buffer between them, so
// a caller on a card reads whole sectors where it can. It counts its reads
// and the bytes they returned.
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

// Reads a ByteStore from its start to its end, as a ByteSource does. Begin()
// names the store, which the caller keeps alive, and goes back to its start.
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
