#include "core/log_line.h"

#include <cstdint>
#include <span>
#include <string_view>

#include "core/number_text.h"

namespace bn::core {

LogLine& LogLine::Text(std::string_view text) noexcept {
  for (const char ch : text) {
    Put(ch);
  }
  return *this;
}

LogLine& LogLine::Number(std::uint64_t value) noexcept { return Text(DecimalText(value).View()); }

LogLine& LogLine::Signed(std::int64_t value) noexcept {
  if (value < 0) {
    Put('-');
    // Negate it as an unsigned number, because the most negative value has no
    // positive counterpart in int64_t.
    return Number(0 - static_cast<std::uint64_t>(value));
  }
  return Number(static_cast<std::uint64_t>(value));
}

LogLine& LogLine::Hex8(std::uint32_t value) noexcept { return Text(HexText<8>(value).View()); }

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

}  // namespace bn::core
