#pragma once

#include <concepts>
#include <cstdint>

// Flags kept in a byte or in another small unsigned number. These functions do
// the arithmetic in 32 bits, so that a caller needs no casts: C++ would do it
// in `int`.

namespace bn::core {

// Whether `flags` has `flag`, or any of the bits of `flag` where it has more
// than one.
template <std::unsigned_integral Flags>
constexpr bool Has(Flags flags, std::uint32_t flag) noexcept {
  return (std::uint32_t{flags} & flag) != 0;
}

// `flags` with the bits of `flag` set, and with them cleared.
template <std::unsigned_integral Flags>
constexpr Flags With(Flags flags, std::uint32_t flag) noexcept {
  return static_cast<Flags>(std::uint32_t{flags} | flag);
}
template <std::unsigned_integral Flags>
constexpr Flags Without(Flags flags, std::uint32_t flag) noexcept {
  return static_cast<Flags>(std::uint32_t{flags} & ~flag);
}

}  // namespace bn::core
