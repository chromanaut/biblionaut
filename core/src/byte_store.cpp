#include "core/byte_store.h"

#include <algorithm>
#include <cstring>
#include <expected>

namespace bn::core {

std::ptrdiff_t MemoryByteStore::ReadAt(std::uint32_t offset, std::span<std::uint8_t> dst) noexcept {
  if (offset >= data_.size()) {
    return 0;
  }
  const std::size_t count = std::min<std::size_t>(dst.size(), data_.size() - offset);
  if (count > 0) {
    std::memcpy(dst.data(), data_.data() + offset, count);
  }
  return static_cast<std::ptrdiff_t>(count);
}

std::ptrdiff_t FileByteStore::ReadAt(std::uint32_t offset, std::span<std::uint8_t> dst) noexcept {
  if (dst.empty()) {
    return 0;
  }
  const std::expected<std::size_t, StorageStatus> read = storage_.ReadAt(file_, offset, dst);
  if (!read) {
    return kError;
  }
  ++reads_;
  bytesRead_ += *read;
  return static_cast<std::ptrdiff_t>(*read);
}

std::ptrdiff_t ByteStoreSource::Read(std::span<std::uint8_t> dst) noexcept {
  if (store_ == nullptr) {
    return kError;
  }
  const std::ptrdiff_t read = store_->ReadAt(offset_, dst);
  if (read > 0) {
    offset_ += static_cast<std::uint32_t>(read);
  }
  return read < 0 ? kError : read;
}

}  // namespace bn::core
