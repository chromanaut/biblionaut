#pragma once

#include <cstdint>
#include <span>

#include "core/display.h"
#include "hw/level_controller.h"
#include "hw/plane_controller.h"

// Controllers for a panel that a firmware does not drive. Start() fails, and
// the other functions accept nothing, so the firmware runs as on a device whose
// panel does not start.

namespace bn::hw {

// The result of SystemPlaneController() (hw/platform.h) on the T5, the PaperS3,
// and the Metalio E-Ink 4 Plus, whose panels have no controller with two image
// planes. Only the checks of such a controller use it.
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

// The controller of the display on one of those boards, in a firmware built
// without the board's panel option.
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
