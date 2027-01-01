#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

// Functions that read and write integers in byte buffers. They access one byte
// at a time, so the processor's byte order and the buffer's alignment do not
// matter. Every format that Biblionaut defines is little-endian. PNG and JPEG
// are big-endian.

namespace bn::core {

constexpr void StoreLe16(std::span<std::uint8_t, 2> out, std::uint16_t value) noexcept {
  out[0] = static_cast<std::uint8_t>(value);
  out[1] = static_cast<std::uint8_t>(value >> 8U);
}

constexpr void StoreLe32(std::span<std::uint8_t, 4> out, std::uint32_t value) noexcept {
  out[0] = static_cast<std::uint8_t>(value);
  out[1] = static_cast<std::uint8_t>(value >> 8U);
  out[2] = static_cast<std::uint8_t>(value >> 16U);
  out[3] = static_cast<std::uint8_t>(value >> 24U);
}

constexpr std::uint16_t LoadLe16(std::span<const std::uint8_t, 2> in) noexcept {
  return static_cast<std::uint16_t>(static_cast<unsigned>(in[0]) | (static_cast<unsigned>(in[1]) << 8U));
}

constexpr std::uint32_t LoadLe32(std::span<const std::uint8_t, 4> in) noexcept {
  return static_cast<std::uint32_t>(in[0]) | (static_cast<std::uint32_t>(in[1]) << 8U) |
         (static_cast<std::uint32_t>(in[2]) << 16U) | (static_cast<std::uint32_t>(in[3]) << 24U);
}

constexpr void StoreLe64(std::span<std::uint8_t, 8> out, std::uint64_t value) noexcept {
  StoreLe32(out.first<4>(), static_cast<std::uint32_t>(value));
  StoreLe32(out.last<4>(), static_cast<std::uint32_t>(value >> 32U));
}

constexpr std::uint64_t LoadLe64(std::span<const std::uint8_t, 8> in) noexcept {
  return std::uint64_t{LoadLe32(in.first<4>())} | (std::uint64_t{LoadLe32(in.last<4>())} << 32U);
}

constexpr std::uint16_t LoadBe16(std::span<const std::uint8_t, 2> in) noexcept {
  return static_cast<std::uint16_t>((static_cast<unsigned>(in[0]) << 8U) | static_cast<unsigned>(in[1]));
}

constexpr std::uint32_t LoadBe32(std::span<const std::uint8_t, 4> in) noexcept {
  return (static_cast<std::uint32_t>(in[0]) << 24U) | (static_cast<std::uint32_t>(in[1]) << 16U) |
         (static_cast<std::uint32_t>(in[2]) << 8U) | static_cast<std::uint32_t>(in[3]);
}

// The same functions at offset `at` of a buffer, which must be long enough.
constexpr void StoreLe16(std::span<std::uint8_t> out, std::size_t at, std::uint16_t value) noexcept {
  StoreLe16(out.subspan(at).first<2>(), value);
}

constexpr void StoreLe32(std::span<std::uint8_t> out, std::size_t at, std::uint32_t value) noexcept {
  StoreLe32(out.subspan(at).first<4>(), value);
}

constexpr std::uint16_t LoadLe16(std::span<const std::uint8_t> in, std::size_t at) noexcept {
  return LoadLe16(in.subspan(at).first<2>());
}

constexpr std::uint32_t LoadLe32(std::span<const std::uint8_t> in, std::size_t at) noexcept {
  return LoadLe32(in.subspan(at).first<4>());
}

constexpr void StoreLe64(std::span<std::uint8_t> out, std::size_t at, std::uint64_t value) noexcept {
  StoreLe64(out.subspan(at).first<8>(), value);
}

constexpr std::uint64_t LoadLe64(std::span<const std::uint8_t> in, std::size_t at) noexcept {
  return LoadLe64(in.subspan(at).first<8>());
}

constexpr std::uint16_t LoadBe16(std::span<const std::uint8_t> in, std::size_t at) noexcept {
  return LoadBe16(in.subspan(at).first<2>());
}

constexpr std::uint32_t LoadBe32(std::span<const std::uint8_t> in, std::size_t at) noexcept {
  return LoadBe32(in.subspan(at).first<4>());
}

}  // namespace bn::core
