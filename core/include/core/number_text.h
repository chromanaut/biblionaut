#pragma once

#include <array>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <string_view>

// Numbers written as digits in memory of their own, for text that is built
// without the heap. The text that View() returns lasts as long as the object:
// a caller that names no object uses it within the same expression.

namespace bn::core {

// `value` in decimal, with no zeros before it. It divides in the type of
// `value`, so that a 32-bit number costs the device no 64-bit division.
template <std::unsigned_integral Number>
class DecimalText {
 public:
  explicit constexpr DecimalText(Number value) noexcept {
    do {
      --first_;
      digits_[first_] = static_cast<char>('0' + (value % 10));
      value = static_cast<Number>(value / 10);
    } while (value != 0);
  }

  constexpr std::string_view View() const noexcept { return {digits_.data() + first_, digits_.size() - first_}; }

 private:
  static constexpr std::size_t kMostDigits = std::numeric_limits<Number>::digits10 + 1;

  std::array<char, kMostDigits> digits_{};
  std::size_t first_ = kMostDigits;
};

// The lowest `Digits` hexadecimal digits of a number, the highest first, with
// the zeros before it and with small letters.
template <std::size_t Digits>
class HexText {
 public:
  static_assert(Digits >= 1 && Digits <= 8);

  explicit constexpr HexText(std::uint32_t value) noexcept {
    constexpr std::string_view kDigits = "0123456789abcdef";
    for (std::size_t at = Digits; at > 0; --at) {
      digits_[at - 1] = kDigits[value & 0xFU];
      value >>= 4U;
    }
  }

  constexpr std::string_view View() const noexcept { return {digits_.data(), digits_.size()}; }

 private:
  std::array<char, Digits> digits_{};
};

}  // namespace bn::core
