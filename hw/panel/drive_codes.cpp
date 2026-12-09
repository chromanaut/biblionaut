#include "hw/drive_codes.h"

#include <algorithm>
#include <utility>

namespace bn::hw {

namespace {

Drive DriveFor(const DriveTable& table, bool fromWhite, bool toWhite) noexcept {
  if (fromWhite) {
    return toWhite ? table.whiteToWhite : table.whiteToBlack;
  }
  return toWhite ? table.blackToWhite : table.blackToBlack;
}

// Four pixels of a row of one bit per pixel, starting at pixel `first`,
// which is a multiple of four, as a nibble with the first pixel in its top
// bit. Pixels past the row's end read as black, and the caller's mask leaves
// them undriven.
unsigned Nibble(std::span<const std::uint8_t> row, std::size_t first) noexcept {
  const std::uint8_t byte = row[first / 8];
  return (first % 8 == 0) ? (static_cast<unsigned>(byte) >> 4U) & 0xFU : static_cast<unsigned>(byte) & 0xFU;
}

// The shift of pixel `pixel` (0 to 3) of a byte's four.
unsigned PixelShift(PixelOrder order, unsigned pixel) noexcept {
  return order == PixelOrder::kFirstLowest ? 2U * pixel : 2U * (3U - pixel);
}

}  // namespace

DriveRows::DriveRows(const DriveTable& table, PixelOrder order) noexcept : order_(order) {
  for (unsigned index = 0; index < codes_.size(); ++index) {
    const unsigned from = index >> 4U;
    const unsigned to = index & 0xFU;
    unsigned byte = 0;
    for (unsigned pixel = 0; pixel < 4; ++pixel) {
      // The nibbles have their first pixel in the top bit; the codes have it
      // where `order` puts it.
      const bool fromWhite = ((from >> (3U - pixel)) & 1U) != 0;
      const bool toWhite = ((to >> (3U - pixel)) & 1U) != 0;
      byte |= unsigned{std::to_underlying(DriveFor(table, fromWhite, toWhite))} << PixelShift(order, pixel);
    }
    codes_[index] = static_cast<std::uint8_t>(byte);
  }
}

bool DriveRows::Make(std::span<const std::uint8_t> from, std::span<const std::uint8_t> to, std::size_t columns,
                     std::span<std::uint8_t> out) const noexcept {
  const std::size_t rowBytes = (columns + 7) / 8;
  const std::size_t outBytes = DriveRowBytes(columns);
  if (from.size() < rowBytes || to.size() < rowBytes || out.size() < outBytes) {
    return false;
  }
  // Eight whole pixels at a time: a byte of each picture produces two bytes of
  // codes. A row is made while the row before is driven, so this loop must
  // be fast.
  const std::size_t wholeBytes = columns / 8;
  for (std::size_t at = 0; at < wholeBytes; ++at) {
    const unsigned fromByte = from[at];
    const unsigned toByte = to[at];
    out[2 * at] = codes_[(fromByte & 0xF0U) | (toByte >> 4U)];
    out[(2 * at) + 1] = codes_[((fromByte & 0x0FU) << 4U) | (toByte & 0x0FU)];
  }
  // The rest, fewer than eight pixels, four at a time.
  for (std::size_t group = 2 * wholeBytes; group < outBytes; ++group) {
    const std::size_t first = group * 4;
    std::uint8_t byte = codes_[(Nibble(from, first) << 4U) | Nibble(to, first)];
    const std::size_t inRow = std::min<std::size_t>(4, columns - first);
    for (auto pixel = static_cast<unsigned>(inRow); pixel < 4; ++pixel) {
      byte = static_cast<std::uint8_t>(byte & ~(3U << PixelShift(order_, pixel)));
    }
    out[group] = byte;
  }
  return true;
}

}  // namespace bn::hw
