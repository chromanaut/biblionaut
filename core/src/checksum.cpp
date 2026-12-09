#include "core/checksum.h"

#include <array>

namespace bn::core {

namespace {

// The standard 256-entry table that holds each byte value's effect on the
// checksum. The compiler computes it, so that each byte costs one lookup.
// It occupies 1 KB of flash.
//
// Two alternatives were timed on an X4, each in isolation and while reading
// 34 books. A 16-entry table, with two lookups per byte, occupies 64 bytes
// and runs at seven tenths of the speed of this one. Four 256-entry tables,
// which process four bytes at once, occupy 4 KB and run nearly twice as
// fast as this one in isolation. With them, however, the books took a tenth
// longer to read, and all of the extra time was in the code that runs
// between one checksum and the next.
constexpr std::array<std::uint32_t, 256> MakeTable() noexcept {
  std::array<std::uint32_t, 256> table{};
  for (std::uint32_t byte = 0; byte < table.size(); ++byte) {
    std::uint32_t crc = byte;
    for (int bit = 0; bit < 8; ++bit) {
      crc = (crc & 1U) != 0 ? (crc >> 1U) ^ 0xEDB88320U : crc >> 1U;
    }
    table[byte] = crc;
  }
  return table;
}

constexpr std::array<std::uint32_t, 256> kTable = MakeTable();

}  // namespace

std::uint32_t Crc32(std::span<const std::uint8_t> data, std::uint32_t crc) noexcept {
  crc = ~crc;
  for (const std::uint8_t byte : data) {
    crc = kTable[(crc ^ byte) & 0xFFU] ^ (crc >> 8U);
  }
  return ~crc;
}

}  // namespace bn::core
