#include "core/checksum.h"

#include <array>

namespace bn::core {

namespace {

// The polynomial in the reflected register: the top bit is the coefficient of
// x^0, and the bottom bit that of x^31. The term x^32 is implicit.
constexpr std::uint32_t kPolynomial = 0xEDB88320U;

// Each entry is the effect of one byte value on the checksum, so each byte of
// data needs one lookup. docs/inflater.md explains why the table has 256
// entries.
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

// Polynomials modulo the CRC's polynomial, in the format of the register.
constexpr std::uint32_t kOne = 0x80000000U;  // x^0.

// Returns the product of two polynomials.
std::uint32_t Times(std::uint32_t a, std::uint32_t b) noexcept {
  std::uint32_t product = 0;
  // Add `b` times x^i for each term x^i of `a`.
  for (std::uint32_t term = kOne; term != 0; term >>= 1U) {
    if ((a & term) != 0) {
      product ^= b;
    }
    b = (b & 1U) != 0 ? (b >> 1U) ^ kPolynomial : b >> 1U;
  }
  return product;
}

// Returns the factor by which `bytes` zero bytes multiply the register, x^(8 *
// bytes), computed by repeated squaring.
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
  // A CRC is linear in the data, apart from its initial value and its final
  // inversion, which are the same for the old and the new data. So the new
  // checksum is the old checksum XOR a change. The change is the register after
  // `difference`, with zero bytes before and after it, if the register starts
  // at zero. The zero bytes before `difference` leave the register at zero, and
  // each zero byte after it multiplies the register by x^8.
  std::uint32_t change = 0;
  for (const std::uint8_t byte : difference) {
    change = kTable[(change ^ byte) & 0xFFU] ^ (change >> 8U);
  }
  return crc ^ Times(change, ZeroBytes(following));
}

}  // namespace bn::core
