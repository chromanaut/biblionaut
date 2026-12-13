#pragma once

#include <cstdint>
#include <span>

namespace bn::core {

// CRC-32 as used by zip, zlib and PNG (polynomial 0xEDB88320, reflected).
//
// Pass the result of one call as `crc` to the next to checksum data that
// arrives in pieces; start with 0.
std::uint32_t Crc32(std::span<const std::uint8_t> data, std::uint32_t crc = 0) noexcept;

// The checksum of a run of bytes whose checksum is `crc`, once some of its
// bytes change. `difference` covers the bytes that change, from the first
// to the last, each as the old byte XOR the new one (so 0 for a byte that
// stays the same), and `following` is how many of the run's bytes come
// after them.
//
// It needs none of the run's other bytes. Its work is a step for each byte
// of `difference`, and multiplications of polynomials, of 32 shifts and
// XORs each: at most two for each bit of `following`, and one more.
std::uint32_t Crc32Change(std::uint32_t crc, std::span<const std::uint8_t> difference,
                          std::uint64_t following) noexcept;

}  // namespace bn::core
