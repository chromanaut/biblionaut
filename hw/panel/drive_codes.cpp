#include "hw/drive_codes.h"

#include <utility>

namespace bn::hw {

namespace {

Drive DriveFor(const DriveTable& table, bool fromWhite, bool toWhite) noexcept {
  if (fromWhite) {
    return toWhite ? table.whiteToWhite : table.whiteToBlack;
  }
  return toWhite ? table.blackToWhite : table.blackToBlack;
}

// Returns the position of pixel `pixel`'s code in a byte of four.
unsigned PixelShift(PixelOrder order, unsigned pixel) noexcept {
  return order == PixelOrder::kFirstLowest ? 2U * pixel : 2U * (3U - pixel);
}

}  // namespace

DriveRows::DriveRows(const DriveTable& table, PixelOrder order) noexcept {
  for (unsigned index = 0; index < codes_.size(); ++index) {
    const unsigned from = index >> 4U;
    const unsigned to = index & 0xFU;
    unsigned byte = 0;
    for (unsigned pixel = 0; pixel < 4; ++pixel) {
      const bool fromWhite = ((from >> (3U - pixel)) & 1U) != 0;
      const bool toWhite = ((to >> (3U - pixel)) & 1U) != 0;
      byte |= unsigned{std::to_underlying(DriveFor(table, fromWhite, toWhite))} << PixelShift(order, pixel);
    }
    codes_[index] = static_cast<std::uint8_t>(byte);
  }
}

bool DriveRows::Make(std::span<const std::uint8_t> from, std::span<const std::uint8_t> to,
                     std::span<std::uint8_t> out) const noexcept {
  if (to.size() != from.size() || out.size() != 2 * from.size()) {
    return false;
  }
  // The caller makes this row while the panel drives another row, so this loop
  // must be fast.
  for (std::size_t at = 0; at < from.size(); ++at) {
    const unsigned fromByte = from[at];
    const unsigned toByte = to[at];
    out[2 * at] = codes_[(fromByte & 0xF0U) | (toByte >> 4U)];
    out[(2 * at) + 1] = codes_[((fromByte & 0x0FU) << 4U) | (toByte & 0x0FU)];
  }
  return true;
}

}  // namespace bn::hw
