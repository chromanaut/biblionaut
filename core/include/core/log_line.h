#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "core/trace_stream.h"

namespace bn::core {

// A line of log text, built piece by piece. The application, its screens, and
// the device checks (checks/) use it. It drops text past kMaxTextLength bytes.
//
// Its functions are in log_line.cpp because the firmware logs hundreds of
// lines. Inlined, they would add almost 40 KB to the X4's book viewer.
class LogLine {
 public:
  LogLine& Text(std::string_view text) noexcept;
  LogLine& Number(std::uint64_t value) noexcept;
  // A signed number, with a minus sign if it is negative.
  LogLine& Signed(std::int64_t value) noexcept;
  // Eight hexadecimal digits, as the logs show checksums.
  LogLine& Hex8(std::uint32_t value) noexcept;
  // Bytes as text, with a '?' for each byte that is not a printable ASCII
  // character.
  LogLine& Bytes(std::span<const std::uint8_t> bytes) noexcept;
  // A number and what it counts: "1 read", "2 reads".
  LogLine& Count(std::uint64_t value, std::string_view one, std::string_view many) noexcept;
  std::string_view View() const noexcept { return {text_.data(), length_}; }
  // Empties the line, to build another.
  void Clear() noexcept { length_ = 0; }

 private:
  void Put(char ch) noexcept;

  std::array<char, kMaxTextLength> text_{};
  std::size_t length_ = 0;
};

// Returns the rate in KB (1,024 bytes) per second, or 0 if no time passed.
inline std::uint64_t KbPerSecond(std::uint64_t bytes, std::uint64_t microseconds) noexcept {
  return microseconds == 0 ? 0 : (bytes * 1'000'000) / microseconds / 1024;
}

inline std::uint32_t Clamped(std::uint64_t value) noexcept {
  return value > UINT32_MAX ? UINT32_MAX : static_cast<std::uint32_t>(value);
}

}  // namespace bn::core
