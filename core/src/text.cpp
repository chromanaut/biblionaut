#include "core/text.h"

#include <algorithm>
#include <cstddef>
#include <string_view>

namespace bn::core {

bool SameBytesButForCase(const char* a, const char* b, std::size_t count) noexcept {
  return std::equal(a, a + count, b, [](char x, char y) { return AsciiLower(x) == AsciiLower(y); });
}

std::string_view TrimAsciiSpace(std::string_view text) noexcept {
  while (!text.empty() && IsAsciiSpace(text.front())) {
    text.remove_prefix(1);
  }
  while (!text.empty() && IsAsciiSpace(text.back())) {
    text.remove_suffix(1);
  }
  return text;
}

}  // namespace bn::core
