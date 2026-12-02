#include "hw/soft_planes.h"

#include <algorithm>
#include <cstdint>

namespace bn::hw {

SoftPlanes::SoftPlanes(core::DisplaySize size, std::span<std::uint8_t> newPlane,
                       std::span<std::uint8_t> oldPlane) noexcept
    : size_(size), new_(newPlane), old_(oldPlane) {}

bool SoftPlanes::Valid() const noexcept {
  const std::size_t bytes = size_.RowBytes() * size_.height;
  return bytes > 0 && new_.size() >= bytes && old_.size() >= bytes;
}

void SoftPlanes::FillWhite() noexcept {
  if (!Valid()) {
    return;
  }
  // Eight white pixels: a set bit is white.
  constexpr std::uint8_t kWhite = 0xFF;
  const std::size_t bytes = size_.RowBytes() * size_.height;
  std::fill_n(new_.begin(), bytes, kWhite);
  std::fill_n(old_.begin(), bytes, kWhite);
}

std::span<std::uint8_t> SoftPlanes::Memory(DisplayPlane plane) const noexcept {
  return plane == DisplayPlane::kNew ? new_ : old_;
}

bool SoftPlanes::RowsFit(std::uint16_t firstRow, std::size_t bytes) const noexcept {
  const std::size_t rowBytes = size_.RowBytes();
  return Valid() && bytes > 0 && bytes % rowBytes == 0 && std::size_t{firstRow} + (bytes / rowBytes) <= size_.height;
}

bool SoftPlanes::WriteRows(DisplayPlane plane, std::uint16_t firstRow, std::span<const std::uint8_t> rows) noexcept {
  if (!RowsFit(firstRow, rows.size())) {
    return false;
  }
  std::copy(rows.begin(), rows.end(), Memory(plane).begin() + static_cast<std::ptrdiff_t>(firstRow * size_.RowBytes()));
  return true;
}

bool SoftPlanes::WriteWindow(DisplayPlane plane, DisplayWindow window, std::span<const std::uint8_t> data) noexcept {
  if (!Valid() || !window.Fits(size_, data.size())) {
    return false;
  }
  const std::size_t rowBytes = size_.RowBytes();
  const std::span<std::uint8_t> memory = Memory(plane);
  for (std::size_t row = 0; row < window.rows; ++row) {
    const std::size_t from = row * window.bytes;
    const std::size_t to = ((window.firstRow + row) * rowBytes) + window.firstByte;
    std::copy_n(data.begin() + static_cast<std::ptrdiff_t>(from), window.bytes,
                memory.begin() + static_cast<std::ptrdiff_t>(to));
  }
  return true;
}

bool SoftPlanes::ReadRows(DisplayPlane plane, std::uint16_t firstRow, std::span<std::uint8_t> rows) const noexcept {
  if (!RowsFit(firstRow, rows.size())) {
    return false;
  }
  const std::span<std::uint8_t> memory = Memory(plane);
  std::copy_n(memory.begin() + static_cast<std::ptrdiff_t>(firstRow * size_.RowBytes()), rows.size(), rows.begin());
  return true;
}

void SoftPlanes::CopyNewToOld() noexcept {
  if (!Valid()) {
    return;
  }
  std::copy_n(new_.begin(), size_.RowBytes() * size_.height, old_.begin());
}

std::span<const std::uint8_t> SoftPlanes::Plane(DisplayPlane plane) const noexcept {
  if (!Valid()) {
    return {};
  }
  return Memory(plane).first(size_.RowBytes() * size_.height);
}

}  // namespace bn::hw
