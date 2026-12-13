#include "core/checksum.h"

#include <array>

namespace bn::core {

namespace {

// The polynomial, as the reflected register holds it: the coefficient of
// x^0 in the top bit and of x^31 in the bottom one, without x^32.
constexpr std::uint32_t kPolynomial = 0xEDB88320U;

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
      crc = (crc & 1U) != 0 ? (crc >> 1U) ^ kPolynomial : crc >> 1U;
    }
    table[byte] = crc;
  }
  return table;
}

constexpr std::array<std::uint32_t, 256> kTable = MakeTable();

// Polynomials modulo the CRC's, held as the register holds them.
constexpr std::uint32_t kOne = 0x80000000U;  // x^0.

// The product of two polynomials.
std::uint32_t Times(std::uint32_t a, std::uint32_t b) noexcept {
  std::uint32_t product = 0;
  // `b` times x^i for each term x^i of `a`.
  for (std::uint32_t term = kOne; term != 0; term >>= 1U) {
    if ((a & term) != 0) {
      product ^= b;
    }
    b = (b & 1U) != 0 ? (b >> 1U) ^ kPolynomial : b >> 1U;
  }
  return product;
}

// What `bytes` zero bytes multiply the register by: x to the power of eight
// times `bytes`, computed by squaring.
std::uint32_t ZeroBytes(std::uint64_t bytes) noexcept {
  std::uint32_t power = kOne;
  std::uint32_t square = kOne >> 8U;  // x^8, for one byte.
  for (; bytes != 0; bytes >>= 1U) {
    if ((bytes & 1U) != 0) {
      power = Times(power, square);
    }
    square = Times(square, square);
  }
  return power;
}

}  // namespace

std::uint32_t Crc32(std::span<const std::uint8_t> data, std::uint32_t crc) noexcept {
  crc = ~crc;
  for (const std::uint8_t byte : data) {
    crc = kTable[(crc ^ byte) & 0xFFU] ^ (crc >> 8U);
  }
  return ~crc;
}

std::uint32_t Crc32Change(std::uint32_t crc, std::span<const std::uint8_t> difference,
                          std::uint64_t following) noexcept {
  // Apart from its starting value and its final inversion, which two runs of
  // the same length share, a CRC is linear in the run's bytes. So the new
  // checksum is the old one XOR the register that a run holding the
  // difference where the bytes changed, and zeros everywhere else, leaves
  // when the register starts at zero. Zeros before the difference leave such
  // a register at zero, and each zero byte after it multiplies the register
  // by x^8.
  std::uint32_t change = 0;
  for (const std::uint8_t byte : difference) {
    change = kTable[(change ^ byte) & 0xFFU] ^ (change >> 8U);
  }
  return crc ^ Times(change, ZeroBytes(following));
}

}  // namespace bn::core
