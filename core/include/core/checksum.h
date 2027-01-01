#pragma once

#include <cstdint>
#include <span>

namespace bn::core {

// Returns the CRC-32 that ZIP, zlib, and PNG use (polynomial 0xEDB88320,
// reflected). To checksum data that arrives in pieces, pass the result of each
// call as `crc` to the next one.
std::uint32_t Crc32(std::span<const std::uint8_t> data, std::uint32_t crc = 0) noexcept;

// Returns the checksum of data whose checksum was `crc`, after some of its
// bytes change. `difference` contains the old bytes XOR the new bytes, from the
// first changed byte to the last. `following` is the number of bytes after the
// last changed byte.
//
// The function does not need the other bytes of the data. Its work is
// proportional to the length of `difference` plus the number of bits in
// `following`.
std::uint32_t Crc32Change(std::uint32_t crc, std::span<const std::uint8_t> difference,
                          std::uint64_t following) noexcept;

}  // namespace bn::core
