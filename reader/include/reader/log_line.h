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
//
// Its functions are in log_line.cpp, not here, so that the hundreds of lines
// that the application and the checks log call them rather than each holding
// a copy of them: inlined, they took about 38 KB of the book viewer
// firmware's image for the X4.
class LogLine {
 public:
  LogLine& Text(std::string_view text) noexcept;
  LogLine& Number(std::uint64_t value) noexcept;
  // A signed number, with a minus sign if it is negative.
  LogLine& Signed(std::int64_t value) noexcept;
  // Eight hexadecimal digits, the form in which the logs show checksums.
  LogLine& Hex8(std::uint32_t value) noexcept;
  // Bytes read from somewhere, as text: any byte that is not a printable
  // ASCII character becomes a '?'.
  LogLine& Bytes(std::span<const std::uint8_t> bytes) noexcept;
  // A number and what it counts: "1 read", "2 reads".
  LogLine& Count(std::uint64_t value, std::string_view one, std::string_view many) noexcept;
  std::string_view View() const noexcept { return {text_.data(), length_}; }
  // Starts another line in the same buffer.
  void Clear() noexcept { length_ = 0; }

 private:
  void Put(char ch) noexcept;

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
