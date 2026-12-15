#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "core/trace_stream.h"

// The application, its screens and the device checks (checks/) write their
// lines of log text with this.

namespace bn::reader {

// A line of text built piece by piece. It drops whatever does not fit.
class LogLine {
 public:
  LogLine& Text(std::string_view text) noexcept {
    for (const char ch : text) {
      Put(ch);
    }
    return *this;
  }
  LogLine& Number(std::uint64_t value) noexcept {
    std::array<char, 20> digits{};
    std::size_t count = 0;
    do {
      digits[count++] = static_cast<char>('0' + (value % 10));
      value /= 10;
    } while (value != 0);
    while (count > 0) {
      Put(digits[--count]);
    }
    return *this;
  }
  // A signed number, with a minus sign if it is negative.
  LogLine& Signed(std::int64_t value) noexcept {
    if (value < 0) {
      Put('-');
      // Negates it as an unsigned number, so that even the most negative
      // value prints correctly.
      return Number(0 - static_cast<std::uint64_t>(value));
    }
    return Number(static_cast<std::uint64_t>(value));
  }
  // Eight hexadecimal digits, the form in which the logs show checksums.
  LogLine& Hex8(std::uint32_t value) noexcept {
    constexpr std::string_view kDigits = "0123456789abcdef";
    for (int shift = 28; shift >= 0; shift -= 4) {
      Put(kDigits[(value >> static_cast<unsigned>(shift)) & 0xFU]);
    }
    return *this;
  }
  // Bytes read from somewhere, as text: any byte that is not a printable
  // ASCII character becomes a '?'.
  LogLine& Bytes(std::span<const std::uint8_t> bytes) noexcept {
    for (const std::uint8_t byte : bytes) {
      Put(byte >= 0x20 && byte < 0x7F ? static_cast<char>(byte) : '?');
    }
    return *this;
  }
  // A number and what it counts: "1 read", "2 reads".
  LogLine& Count(std::uint64_t value, std::string_view one, std::string_view many) noexcept {
    return Number(value).Text(value == 1 ? one : many);
  }
  std::string_view View() const noexcept { return {text_.data(), length_}; }
  // Starts another line in the same buffer.
  void Clear() noexcept { length_ = 0; }

 private:
  void Put(char ch) noexcept {
    if (length_ < text_.size()) {
      text_[length_++] = ch;
    }
  }

  std::array<char, core::kMaxTextLength> text_{};
  std::size_t length_ = 0;
};

// KB (of 1024 bytes) a second; 0 if no time passed.
inline std::uint64_t KbPerSecond(std::uint64_t bytes, std::uint64_t microseconds) noexcept {
  return microseconds == 0 ? 0 : (bytes * 1'000'000) / microseconds / 1024;
}

inline std::uint32_t Clamped(std::uint64_t value) noexcept {
  return value > UINT32_MAX ? UINT32_MAX : static_cast<std::uint32_t>(value);
}

}  // namespace bn::reader
