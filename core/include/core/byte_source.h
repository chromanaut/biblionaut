#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

namespace bn::core {

// A stream of bytes that a caller reads once, from start to end, such as a
// file, a ZIP entry that is being inflated, or a block of memory. Parsers and
// decoders read their input through this interface.
class ByteSource {
 public:
  static constexpr std::ptrdiff_t kError = -1;

  // Reads up to dst.size() bytes. Returns the number of bytes read, which may
  // be smaller than requested. Returns 0 only at the end of the data, or if dst
  // is empty, and kError if the source failed.
  [[nodiscard]] virtual std::ptrdiff_t Read(std::span<std::uint8_t> dst) noexcept = 0;

 protected:
  ~ByteSource() = default;  // Never destroyed through the interface.
};

// A ByteSource over memory that the caller keeps alive.
class MemoryByteSource final : public ByteSource {
 public:
  explicit MemoryByteSource(std::span<const std::uint8_t> data) noexcept : data_(data) {}

  [[nodiscard]] std::ptrdiff_t Read(std::span<std::uint8_t> dst) noexcept override;

  std::size_t Remaining() const noexcept { return data_.size() - position_; }

 private:
  std::span<const std::uint8_t> data_;
  std::size_t position_ = 0;
};

}  // namespace bn::core
