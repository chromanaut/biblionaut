#include "reader/log_line.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace bn::reader {

LogLine& LogLine::Text(std::string_view text) noexcept {
  for (const char ch : text) {
    Put(ch);
  }
  return *this;
}

LogLine& LogLine::Number(std::uint64_t value) noexcept {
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

LogLine& LogLine::Signed(std::int64_t value) noexcept {
  if (value < 0) {
    Put('-');
    // Negates it as an unsigned number, so that even the most negative value
    // prints correctly.
    return Number(0 - static_cast<std::uint64_t>(value));
  }
  return Number(static_cast<std::uint64_t>(value));
}

LogLine& LogLine::Hex8(std::uint32_t value) noexcept {
  constexpr std::string_view kDigits = "0123456789abcdef";
  for (int shift = 28; shift >= 0; shift -= 4) {
    Put(kDigits[(value >> static_cast<unsigned>(shift)) & 0xFU]);
  }
  return *this;
}

LogLine& LogLine::Bytes(std::span<const std::uint8_t> bytes) noexcept {
  for (const std::uint8_t byte : bytes) {
    Put(byte >= 0x20 && byte < 0x7F ? static_cast<char>(byte) : '?');
  }
  return *this;
}

LogLine& LogLine::Count(std::uint64_t value, std::string_view one, std::string_view many) noexcept {
  return Number(value).Text(value == 1 ? one : many);
}

void LogLine::Put(char ch) noexcept {
  if (length_ < text_.size()) {
    text_[length_++] = ch;
  }
}

}  // namespace bn::reader
