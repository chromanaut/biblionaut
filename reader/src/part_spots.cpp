#include "reader/part_spots.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>

namespace bn::reader {

bool PartSpots::Add(const Area& area) noexcept {
  if (areaCount == areas.size()) {
    return false;
  }
  areas[areaCount++] = area;
  return true;
}

bool PartSpots::Has(Part part) const noexcept {
  return std::any_of(areas.begin(), areas.begin() + static_cast<std::ptrdiff_t>(areaCount),
                     [part](const Area& area) { return area.part == part; });
}

PartSpots::Hit PartSpots::At(std::int32_t x, std::int32_t y) const noexcept {
  for (std::size_t index = 0; index < areaCount; ++index) {
    const Area& area = areas[index];
    if (x >= area.left && x < area.right && y >= area.top && y < area.bottom) {
      return {.part = area.part, .which = area.which};
    }
  }
  if (const std::optional<std::size_t> row = RowAt(y)) {
    return {.part = Part::kRow, .which = *row};
  }
  return {};
}

std::optional<std::size_t> PartSpots::RowAt(std::int32_t y) const noexcept {
  for (std::size_t row = 0; row < count && row < rows.size(); ++row) {
    if (y >= rows[row].top && y < rows[row].bottom) {
      return row;
    }
  }
  return std::nullopt;
}

std::uint16_t PartSpots::ValueAt(std::size_t row, std::int32_t x, std::uint16_t most) const noexcept {
  if (row >= count || row >= rows.size()) {
    return 0;
  }
  const std::int64_t from = rows[row].from;
  const std::int64_t length = std::max<std::int64_t>(rows[row].to - from, 1);
  const std::int64_t along = std::clamp<std::int64_t>(x - from, 0, length);
  return static_cast<std::uint16_t>(((along * most) + (length / 2)) / length);
}

PagePixel PixelUnder(std::uint16_t across, std::uint16_t down, std::int32_t width, std::int32_t height) noexcept {
  constexpr std::int32_t kWhole = 1000;
  const auto along = [](std::uint16_t thousandths, std::int32_t length) {
    return std::clamp<std::int32_t>(thousandths * length / kWhole, 0, std::max<std::int32_t>(length - 1, 0));
  };
  return {.x = along(across, width), .y = along(down, height)};
}

}  // namespace bn::reader
