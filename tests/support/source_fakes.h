#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "core/byte_source.h"

namespace bn::test {

// A source that returns at most `piece` bytes from each call, and counts the
// calls and the bytes that it returned. The bytes must outlive the source.
class PieceSource final : public core::ByteSource {
 public:
  PieceSource(std::span<const std::uint8_t> bytes, std::size_t piece) : bytes_(bytes), piece_(piece) {}
  // Reads the bytes of a text.
  PieceSource(std::string_view text, std::size_t piece)
      // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast): characters, as the bytes they are.
      : PieceSource(std::span(reinterpret_cast<const std::uint8_t*>(text.data()), text.size()), piece) {}

  [[nodiscard]] std::ptrdiff_t Read(std::span<std::uint8_t> dst) noexcept override {
    ++calls_;
    largestAsked_ = std::max(largestAsked_, dst.size());
    if (failAt_ <= taken_) {
      return kError;
    }
    const std::size_t count = std::min({dst.size(), piece_, bytes_.size() - taken_, failAt_ - taken_});
    std::copy_n(bytes_.begin() + static_cast<std::ptrdiff_t>(taken_), count, dst.begin());
    taken_ += count;
    return static_cast<std::ptrdiff_t>(count);
  }

  std::size_t Taken() const { return taken_; }
  // Returns the number of reads, including failed ones.
  int Calls() const { return calls_; }
  // Returns the most bytes that one read requested.
  std::size_t LargestAsked() const { return largestAsked_; }
  // Makes every read fail after the source has returned `at` bytes.
  void FailAt(std::size_t at) { failAt_ = at; }

 private:
  std::span<const std::uint8_t> bytes_;
  std::size_t piece_;
  std::size_t taken_ = 0;
  int calls_ = 0;
  std::size_t largestAsked_ = 0;
  std::size_t failAt_ = SIZE_MAX;
};

}  // namespace bn::test
