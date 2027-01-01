#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <span>
#include <string_view>

#include "core/byte_source.h"
#include "core/byte_store.h"

// The check, the input, and the sources that the fuzz targets share
// (docs/fuzzing.md).

namespace bn::fuzz {

// Aborts the program unless `holds`, after it prints `what` and the position. A
// target calls it, through BN_FUZZ_CHECK, to report a fault that no sanitizer
// reports. The fuzzing engine then saves the input.
inline void Check(bool holds, const char* file, int line, const char* condition, const char* what) noexcept {
  if (!holds) {
    std::fprintf(stderr, "%s:%d: %s (%s)\n", file, line, what, condition);
    std::abort();
  }
}

// A macro, so that the message contains the file, the line, and the text of the
// condition.
// NOLINTNEXTLINE(cppcoreguidelines-macro-usage)
#define BN_FUZZ_CHECK(condition, what) ::bn::fuzz::Check((condition), __FILE__, __LINE__, #condition, what)

// Reads the bytes that a target receives, from front to back. The first bytes
// are usually the target's choices, such as how much memory the code under test
// has. Byte() returns zero past the end, so a target accepts an input of any
// length, including an empty one.
class Input {
 public:
  Input(const std::uint8_t* data, std::size_t size) noexcept : bytes_(data, size) {}

  std::uint8_t Byte() noexcept {
    if (bytes_.empty()) {
      return 0;
    }
    const std::uint8_t byte = bytes_.front();
    bytes_ = bytes_.subspan(1);
    return byte;
  }

  // Reads a number of two bytes, low byte first.
  std::uint32_t Number16() noexcept {
    const std::uint32_t low = Byte();
    return low | (std::uint32_t{Byte()} << 8U);
  }

  // Reads the next `count` bytes, or all that are left if there are fewer.
  std::span<const std::uint8_t> Take(std::size_t count) noexcept {
    const std::span<const std::uint8_t> taken = bytes_.first(std::min(count, bytes_.size()));
    bytes_ = bytes_.subspan(taken.size());
    return taken;
  }

  // Reads all bytes that are left.
  std::span<const std::uint8_t> Rest() noexcept { return Take(bytes_.size()); }
  // Returns whether no bytes are left.
  bool Empty() const noexcept { return bytes_.empty(); }

 private:
  std::span<const std::uint8_t> bytes_;
};

// A source in memory that returns at most `piece` bytes from a call, and counts
// its calls and the bytes that it returned.
class PiecewiseSource final : public core::ByteSource {
 public:
  PiecewiseSource(std::span<const std::uint8_t> bytes, std::size_t piece) noexcept
      : bytes_(bytes), piece_(std::max<std::size_t>(piece, 1)) {}

  [[nodiscard]] std::ptrdiff_t Read(std::span<std::uint8_t> dst) noexcept override {
    ++calls_;
    const std::size_t count = std::min({dst.size(), piece_, bytes_.size() - taken_});
    if (count != 0) {
      std::memcpy(dst.data(), bytes_.data() + taken_, count);
    }
    taken_ += count;
    return static_cast<std::ptrdiff_t>(count);
  }

  // Return how many bytes Read() has returned, and how many calls it received.
  std::size_t Taken() const noexcept { return taken_; }
  std::size_t Calls() const noexcept { return calls_; }

 private:
  std::span<const std::uint8_t> bytes_;
  std::size_t piece_;
  std::size_t taken_ = 0;
  std::size_t calls_ = 0;
};

// A store in memory that counts the bytes that it returned, so that a target
// can check how much a step reads.
class CountedStore final : public core::ByteStore {
 public:
  explicit CountedStore(std::span<const std::uint8_t> bytes) noexcept : bytes_(bytes) {}

  [[nodiscard]] std::ptrdiff_t ReadAt(std::uint32_t offset, std::span<std::uint8_t> dst) noexcept override {
    if (offset >= bytes_.size()) {
      return 0;
    }
    const std::size_t count = std::min<std::size_t>(dst.size(), bytes_.size() - offset);
    std::memcpy(dst.data(), bytes_.data() + offset, count);
    taken_ += count;
    return static_cast<std::ptrdiff_t>(count);
  }

  // Returns how many bytes ReadAt() has returned.
  std::size_t Taken() const noexcept { return taken_; }

 private:
  std::span<const std::uint8_t> bytes_;
  std::size_t taken_ = 0;
};

// Returns whether `text` consists of whole UTF-8 characters: each lead byte has
// its continuation bytes, and each continuation byte has a lead byte. The
// function does not check that the characters are valid.
inline bool IsWholeCharacters(std::string_view text) noexcept {
  std::size_t at = 0;
  while (at < text.size()) {
    const auto first = static_cast<unsigned char>(text[at]);
    std::size_t length = 0;
    if (first < 0x80U) {
      length = 1;
    } else if ((first & 0xE0U) == 0xC0U) {
      length = 2;
    } else if ((first & 0xF0U) == 0xE0U) {
      length = 3;
    } else if ((first & 0xF8U) == 0xF0U) {
      length = 4;
    } else {
      return false;
    }
    if (text.size() - at < length) {
      return false;
    }
    for (std::size_t i = 1; i < length; ++i) {
      if ((static_cast<unsigned char>(text[at + i]) & 0xC0U) != 0x80U) {
        return false;
      }
    }
    at += length;
  }
  return true;
}

// Swaps the case of each ASCII letter in `text`. Targets use it because a book
// may write a file's name in another case than the ZIP file does.
inline void SwapAsciiCase(std::span<char> text) noexcept {
  for (char& ch : text) {
    if (ch >= 'A' && ch <= 'Z') {
      ch = static_cast<char>(ch - 'A' + 'a');
    } else if (ch >= 'a' && ch <= 'z') {
      ch = static_cast<char>(ch - 'a' + 'A');
    }
  }
}

// Reads every byte of `text`, so that AddressSanitizer reports a text that
// extends past its memory. Returns the sum of the bytes, which only keeps the
// compiler from removing the reads.
inline std::uint32_t Touch(std::string_view text) noexcept {
  std::uint32_t sum = 0;
  for (const char ch : text) {
    sum += static_cast<unsigned char>(ch);
  }
  return sum;
}

}  // namespace bn::fuzz
