#include "reader/row_spots.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>

namespace bn::reader {

RowSpots::Hit RowSpots::At(std::int32_t x, std::int32_t y) const noexcept {
  const bool right = x >= width / 2;
  if (y < barBottom) {
    return {.part = back && right ? Part::kBack : Part::kNothing};
  }
  if ((earlier || later) && y >= footTop) {
    if (right) {
      return {.part = later ? Part::kLater : Part::kNothing};
    }
    return {.part = earlier ? Part::kEarlier : Part::kNothing};
  }
  if (const std::optional<std::size_t> row = RowAt(y)) {
    return {.part = Part::kRow, .row = *row};
  }
  return {};
}

std::optional<std::size_t> RowSpots::RowAt(std::int32_t y) const noexcept {
  for (std::size_t row = 0; row < count && row < rows.size(); ++row) {
    if (y >= rows[row].top && y < rows[row].bottom) {
      return row;
    }
  }
  return std::nullopt;
}

std::uint16_t RowSpots::ValueAt(std::size_t row, std::int32_t x, std::uint16_t most) const noexcept {
  if (row >= count || row >= rows.size()) {
    return 0;
  }
  const std::int64_t from = rows[row].from;
  const std::int64_t length = std::max<std::int64_t>(rows[row].to - from, 1);
  const std::int64_t along = std::clamp<std::int64_t>(x - from, 0, length);
  return static_cast<std::uint16_t>(((along * most) + (length / 2)) / length);
}

}  // namespace bn::reader
