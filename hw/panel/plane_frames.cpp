#include "hw/plane_frames.h"

#include <algorithm>
#include <cstddef>

namespace bn::hw {

namespace {

bool Flat(const DriveTable& table) noexcept {
  return table.blackToBlack == table.blackToWhite && table.blackToBlack == table.whiteToBlack &&
         table.blackToBlack == table.whiteToWhite;
}

}  // namespace

PlaneFrameRows::PlaneFrameRows(const DriveTable& table, PixelOrder order, core::DisplaySize size,
                               std::span<const std::uint8_t> from, std::span<const std::uint8_t> to) noexcept
    : rows_(table, order),
      size_(size),
      from_(from),
      to_(to),
      flat_(Flat(table)),
      flatByte_(DriveByte(table.blackToBlack)) {}

void PlaneFrameRows::Row(std::uint16_t row, std::span<std::uint8_t> codes) noexcept {
  const std::size_t codeBytes = std::min(DriveRowBytes(size_.width), codes.size());
  const std::size_t rowBytes = size_.RowBytes();
  const std::size_t at = static_cast<std::size_t>(row) * rowBytes;
  const bool inPanel = row < size_.height && from_.size() >= at + rowBytes && to_.size() >= at + rowBytes;
  if (flat_ && inPanel) {
    std::fill_n(codes.begin(), codeBytes, flatByte_);
    return;
  }
  if (!inPanel ||
      !rows_.Make(from_.subspan(at, rowBytes), to_.subspan(at, rowBytes), size_.width, codes.first(codeBytes))) {
    std::fill_n(codes.begin(), codeBytes, DriveByte(Drive::kNone));
  }
}

}  // namespace bn::hw
