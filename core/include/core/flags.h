#pragma once

#include <concepts>
#include <cstdint>

// Functions for flags in a byte or another small unsigned integer. They compute
// in 32 bits, so a caller needs no casts, which C++'s promotion to `int` would
// otherwise require.

namespace bn::core {

// Returns whether `flags` has any of the bits of `flag` set.
template <std::unsigned_integral Flags>
constexpr bool Has(Flags flags, std::uint32_t flag) noexcept {
  return (std::uint32_t{flags} & flag) != 0;
}

// Return `flags` with the bits of `flag` set, and with them cleared.
template <std::unsigned_integral Flags>
constexpr Flags With(Flags flags, std::uint32_t flag) noexcept {
  return static_cast<Flags>(std::uint32_t{flags} | flag);
}
template <std::unsigned_integral Flags>
constexpr Flags Without(Flags flags, std::uint32_t flag) noexcept {
  return static_cast<Flags>(std::uint32_t{flags} & ~flag);
}

}  // namespace bn::core
