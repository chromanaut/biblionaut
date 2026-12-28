#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>

#include "core/byte_source.h"

namespace bn::test {

// A source that returns at most `piece` bytes from each call, and counts the
// bytes it has returned. The caller keeps the bytes.
class PieceSource final : public core::ByteSource {
 public:
  PieceSource(std::span<const std::uint8_t> bytes, std::size_t piece) : bytes_(bytes), piece_(piece) {}

  [[nodiscard]] std::ptrdiff_t Read(std::span<std::uint8_t> dst) noexcept override {
    if (failAt_ <= taken_) {
      return kError;
    }
    const std::size_t count = std::min({dst.size(), piece_, bytes_.size() - taken_, failAt_ - taken_});
    std::copy_n(bytes_.begin() + static_cast<std::ptrdiff_t>(taken_), count, dst.begin());
    taken_ += count;
    return static_cast<std::ptrdiff_t>(count);
  }

  std::size_t Taken() const { return taken_; }
  // The source fails once it has returned this many bytes.
  void FailAt(std::size_t at) { failAt_ = at; }

 private:
  std::span<const std::uint8_t> bytes_;
  std::size_t piece_;
  std::size_t taken_ = 0;
  std::size_t failAt_ = SIZE_MAX;
};

}  // namespace bn::test
