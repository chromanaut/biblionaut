#pragma once

#include <cstdint>
#include <span>

#include "core/display.h"
#include "hw/level_controller.h"
#include "hw/plane_controller.h"

// Stand-ins for a panel that a firmware does not drive. Each has the panel's
// size, fails to start, and accepts nothing, so the drawing code finds that
// the panel cannot be set up, and the rest of the firmware runs as on any
// device whose panel did not start.
//
// The T5, the PaperS3 and the Metalio E-Ink 4 Plus have no controller with
// two planes of one bit per pixel, which only the checks of such a
// controller use, so on those boards AbsentPlanes is always that
// controller. AbsentLevels takes the panel's place in a firmware built
// without the board's panel option. The Metalio E-Ink 4's panel has such a
// controller, which the firmware does not drive, and AbsentPlanes takes its
// place.

namespace bn::hw {

class AbsentPlanes final : public PlaneController {
 public:
  explicit constexpr AbsentPlanes(core::DisplaySize size) noexcept : size_(size) {}

  core::DisplaySize Size() const noexcept override { return size_; }
  PlaneKeeping PlanesKept() const noexcept override { return PlaneKeeping::kCopying; }
  [[nodiscard]] bool Start() noexcept override { return false; }
  [[nodiscard]] bool WriteRows(DisplayPlane /*plane*/, std::uint16_t /*firstRow*/,
                               std::span<const std::uint8_t> /*rows*/) noexcept override {
    return false;
  }
  [[nodiscard]] bool WriteWindow(DisplayPlane /*plane*/, DisplayWindow /*window*/,
                                 std::span<const std::uint8_t> /*bytes*/) noexcept override {
    return false;
  }
  [[nodiscard]] bool ReadRows(DisplayPlane /*plane*/, std::uint16_t /*firstRow*/,
                              std::span<std::uint8_t> /*rows*/) noexcept override {
    return false;
  }
  [[nodiscard]] bool StartRefresh(core::RefreshMode /*mode*/, AfterRefresh /*after*/) noexcept override {
    return false;
  }
  bool Busy() noexcept override { return false; }
  [[nodiscard]] bool PowerOff() noexcept override { return true; }
  [[nodiscard]] bool Sleep() noexcept override { return true; }
  void Stop() noexcept override {}

 private:
  core::DisplaySize size_;
};

class AbsentLevels final : public LevelController {
 public:
  explicit constexpr AbsentLevels(core::DisplaySize size) noexcept : size_(size) {}

  core::DisplaySize Size() const noexcept override { return size_; }
  [[nodiscard]] bool Start() noexcept override { return false; }
  std::span<std::uint8_t> NextImage() noexcept override { return {}; }
  [[nodiscard]] bool StartRefresh(core::RefreshMode /*mode*/) noexcept override { return false; }
  bool Busy() noexcept override { return false; }
  bool LastSent() const noexcept override { return false; }
  [[nodiscard]] bool Sleep() noexcept override { return true; }

 private:
  core::DisplaySize size_;
};

}  // namespace bn::hw
