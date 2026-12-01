#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

#include "core/display.h"
#include "hw/plane_controller.h"

// The two planes of a panel whose controller is the firmware itself, kept in
// memory: a panel driven frame by frame, the T5's, has no controller of its
// own to hold them. They are written and read as hw/plane_controller.h says
// a controller's are, and kept by copying (PlaneKeeping::kCopying): after a
// refresh, CopyNewToOld().
//
// Whether the panel is started or busy is its owner's to check: this holds
// the bytes alone.

namespace bn::hw {

class SoftPlanes {
 public:
  // Planes of `size`, in `newPlane` and `oldPlane`, each size.RowBytes() *
  // size.height bytes, which the caller keeps for as long as this lives.
  // Valid() says whether they are as long as that.
  SoftPlanes(core::DisplaySize size, std::span<std::uint8_t> newPlane, std::span<std::uint8_t> oldPlane) noexcept;

  bool Valid() const noexcept;
  core::DisplaySize Size() const noexcept { return size_; }

  // Both planes white.
  void FillWhite() noexcept;

  // As PlaneController's: false, writing nothing, if what is given does not
  // fit, or the planes are not Valid().
  [[nodiscard]] bool WriteRows(DisplayPlane plane, std::uint16_t firstRow, std::span<const std::uint8_t> rows) noexcept;
  [[nodiscard]] bool WriteWindow(DisplayPlane plane, DisplayWindow window, std::span<const std::uint8_t> data) noexcept;
  [[nodiscard]] bool ReadRows(DisplayPlane plane, std::uint16_t firstRow, std::span<std::uint8_t> rows) const noexcept;

  // What a refresh leaves: the new image in both planes.
  void CopyNewToOld() noexcept;

  // What a plane holds; empty if the planes are not Valid().
  std::span<const std::uint8_t> Plane(DisplayPlane plane) const noexcept;

 private:
  std::span<std::uint8_t> Memory(DisplayPlane plane) const noexcept;
  // Whether `bytes` bytes are whole rows that fit from `firstRow`.
  bool RowsFit(std::uint16_t firstRow, std::size_t bytes) const noexcept;

  core::DisplaySize size_;
  std::span<std::uint8_t> new_;
  std::span<std::uint8_t> old_;
};

}  // namespace bn::hw
