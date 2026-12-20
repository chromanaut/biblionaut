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

// What the fuzz targets share.

namespace bn::fuzz {

// Unless `holds`, prints what was wrong and where, and aborts the program.
// A target reports a fault that no sanitizer would catch this way: the
// engine keeps the input that caused it, and the program that runs through
// the kept inputs fails.
inline void Check(bool holds, const char* file, int line, const char* condition, const char* what) noexcept {
  if (!holds) {
    std::fprintf(stderr, "%s:%d: %s (%s)\n", file, line, what, condition);
    std::abort();
  }
}

// A macro, so that the check records the file, the line and the text of
// the condition.
// NOLINTNEXTLINE(cppcoreguidelines-macro-usage)
#define BN_FUZZ_CHECK(condition, what) ::bn::fuzz::Check((condition), __FILE__, __LINE__, #condition, what)

// The bytes a target receives, read from the front a few at a time. A
// target reads its choices (the size of the pieces to read, how much memory
// to provide) from the first bytes, and the input it tests from the rest.
// Past the end, every byte reads as zero, so a target accepts an input of
// any length, including an empty one.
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

  // A number of two bytes, the low one first.
  std::uint32_t Number16() noexcept {
    const std::uint32_t low = Byte();
    return low | (std::uint32_t{Byte()} << 8U);
  }

  // The next `count` bytes, or as many as there are.
  std::span<const std::uint8_t> Take(std::size_t count) noexcept {
    const std::span<const std::uint8_t> taken = bytes_.first(std::min(count, bytes_.size()));
    bytes_ = bytes_.subspan(taken.size());
    return taken;
  }

  // Everything that is left.
  std::span<const std::uint8_t> Rest() noexcept { return Take(bytes_.size()); }
  // Whether nothing is left.
  bool Empty() const noexcept { return bytes_.empty(); }

 private:
  std::span<const std::uint8_t> bytes_;
};

// A source over memory that returns at most `piece` bytes per call, and
// counts the calls made to it and the bytes it returned.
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

  // How many bytes it has returned, and in how many calls.
  std::size_t Taken() const noexcept { return taken_; }
  std::size_t Calls() const noexcept { return calls_; }

 private:
  std::span<const std::uint8_t> bytes_;
  std::size_t piece_;
  std::size_t taken_ = 0;
  std::size_t calls_ = 0;
};

// A file in memory that counts the bytes read from it, so that a target can
// check how much a step read.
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

  // How many bytes it has returned.
  std::size_t Taken() const noexcept { return taken_; }

 private:
  std::span<const std::uint8_t> bytes_;
  std::size_t taken_ = 0;
};

// Whether `text` consists of whole UTF-8 characters: each lead byte is
// followed by as many continuation bytes as it requires, and no
// continuation byte appears without a lead byte. (The function does not
// check which characters they are.)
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

// Makes each ASCII capital in `text` its small letter, and each small
// letter its capital: the same name in another case, as a book made where
// file names ignore case can write it.
inline void SwapAsciiCase(std::span<char> text) noexcept {
  for (char& ch : text) {
    if (ch >= 'A' && ch <= 'Z') {
      ch = static_cast<char>(ch - 'A' + 'a');
    } else if (ch >= 'a' && ch <= 'z') {
      ch = static_cast<char>(ch - 'a' + 'A');
    }
  }
}

// Reads every byte of `text`, so that a sanitizer catches text whose bytes
// are not all there. The sum serves only to keep the compiler from
// optimizing the reads away.
inline std::uint32_t Touch(std::string_view text) noexcept {
  std::uint32_t sum = 0;
  for (const char ch : text) {
    sum += static_cast<unsigned char>(ch);
  }
  return sum;
}

}  // namespace bn::fuzz
