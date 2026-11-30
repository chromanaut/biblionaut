#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

#include "core/clock.h"
#include "core/display.h"
#include "core/trace.h"
#include "desktop/device_profile.h"
#include "hw/plane_controller.h"

// The desktop's stand-in for the e-ink panel.

namespace bn::hw {

// A picture of `size`, rows as hw::PlaneController::WriteRows() takes them, as the
// bytes of a PNG file: 1 bit per pixel, not compressed.
std::vector<std::uint8_t> EncodePng(core::DisplaySize size, std::span<const std::uint8_t> rows);

// A picture of `size` in four levels, a byte a pixel from 0 for black to 3
// for white, row after row, as the bytes of a PNG file: 2 bits per pixel,
// not compressed.
std::vector<std::uint8_t> EncodeFourLevelPng(core::DisplaySize size, std::span<const std::uint8_t> levels);

// Behaves like a device's panel as far as the code driving it can tell: it
// is the device's size, keeps the two planes, refuses work while a refresh
// is "running" (for as long as the device's takes), and works out what the
// panel would show afterwards. A fast refresh leaves alone the pixels where
// both planes say white, and drives the rest to what the new-image plane
// says. Its planes are kept the way the device's are (core/display.h):
//
//  - swapping, as the X4's: after a fast refresh the two planes have
//    changed places, and switching the drive voltages off puts them back in
//    their first places;
//  - copying, as the X3's: every refresh copies the new image into the
//    old-image plane, and switching off changes nothing.
//
// A device whose panel has grays (its profile's levels are 4) takes the
// gray pass too, as core/display.h sets it out: a pixel the old-image
// plane marks is moved two levels towards white, or one where the
// new-image plane marks it as well. Whether the planes change places in a
// gray pass has not been read back from a device; here they do not.
//
// So code that lets the old-image plane fall out of step with the panel,
// or that relies across a switch-off on what it wrote before, gets the same
// wrong pixels here that it would on a device.
class SimDisplay final : public hw::PlaneController {
 public:
  // The panel of `device`, which must stay alive as long as this does. If
  // `outputPrefix` is not empty, the picture after each refresh is saved as
  // <outputPrefix>-001.png, -002.png, and so on. `speed` divides the
  // device's times, for tests that cannot wait as long as a real panel
  // takes.
  SimDisplay(core::Clock& clock, const DeviceProfile& device, std::string outputPrefix, std::uint32_t speed = 1);

  const DeviceProfile& Device() const noexcept { return device_; }

  core::DisplaySize Size() const noexcept override { return device_.panel; }
  core::PanelTurn ReadingTurn() const noexcept override { return static_cast<core::PanelTurn>(device_.turn); }
  std::uint32_t Levels() const noexcept override { return device_.levels; }
  hw::PlaneKeeping PlanesKept() const noexcept override { return device_.planes; }
  [[nodiscard]] bool Start() noexcept override;
  [[nodiscard]] bool WriteRows(hw::DisplayPlane plane, std::uint16_t firstRow,
                               std::span<const std::uint8_t> rows) noexcept override;
  [[nodiscard]] bool WriteWindow(hw::DisplayPlane plane, hw::DisplayWindow window,
                                 std::span<const std::uint8_t> data) noexcept override;
  [[nodiscard]] bool ReadRows(hw::DisplayPlane plane, std::uint16_t firstRow,
                              std::span<std::uint8_t> rows) noexcept override;
  [[nodiscard]] bool StartRefresh(core::RefreshMode mode, hw::AfterRefresh after) noexcept override;
  [[nodiscard]] bool StartGrayRefresh(hw::AfterRefresh after) noexcept override;
  bool Busy() noexcept override;
  [[nodiscard]] bool PowerOff() noexcept override;
  [[nodiscard]] bool Sleep() noexcept override;

  // What the panel shows (once the refresh in progress, if any, is over),
  // in black and white, as WriteRows() takes rows: a gray counts as black.
  std::span<const std::uint8_t> Shown() const noexcept { return shown_; }
  // The same, a byte a pixel, row after row: its level, from 0 for black to
  // Levels() - 1 for white.
  std::span<const std::uint8_t> ShownLevels() const noexcept { return shownLevels_; }

  // The last refresh: how it was made, when it began, and when the picture
  // was finished, on the clock's time and shortened by `speed`. (A switch-off
  // that follows it keeps the panel busy longer, and changes nothing that is
  // shown.) Before the first refresh, one that was over at 0.
  struct Refresh {
    core::RefreshMode mode = core::RefreshMode::kFull;
    bool gray = false;  // The gray pass, not a refresh of `mode`.
    std::uint64_t startUs = 0;
    std::uint64_t doneUs = 0;
  };
  const Refresh& LastRefresh() const noexcept { return lastRefresh_; }
  // What the panel showed before the last refresh began.
  std::span<const std::uint8_t> ShownBefore() const noexcept { return shownBefore_; }
  std::span<const std::uint8_t> ShownLevelsBefore() const noexcept { return shownLevelsBefore_; }

  // What the plane now in that role holds.
  std::span<const std::uint8_t> Plane(hw::DisplayPlane plane) const noexcept;
  int RefreshCount() const noexcept { return refreshCount_; }
  bool Started() const noexcept { return started_; }
  bool Powered() const noexcept { return powered_; }

 private:
  void SavePicture();
  // Sets the levels of the pixels that a refresh drove to what `rows`
  // says, those where `driven` has a set bit: black, or white.
  void ShowLevels(std::span<const std::uint8_t> rows, std::span<const std::uint8_t> driven) noexcept;
  // What a refresh leaves in the planes besides, on a panel that copies.
  void KeepAfterRefresh() noexcept;
  void Finish(std::uint64_t durationUs, core::SpanId span, hw::AfterRefresh after, Refresh refresh);
  // The memory now in the role of `plane`.
  std::vector<std::uint8_t>& Memory(hw::DisplayPlane plane) noexcept;
  const std::vector<std::uint8_t>& Memory(hw::DisplayPlane plane) const noexcept;
  void BeginBusy(std::uint64_t durationUs, core::SpanId span, std::uint32_t argument) noexcept;

  core::Clock& clock_;
  const DeviceProfile& device_;
  std::string outputPrefix_;
  std::uint32_t speed_;
  // The controller's two memories, and which of them is the new-image
  // plane at the moment; the other is the old-image plane.
  std::array<std::vector<std::uint8_t>, 2> memory_;
  std::size_t newIs_ = 0;
  std::vector<std::uint8_t> shown_;
  std::vector<std::uint8_t> shownBefore_;
  std::vector<std::uint8_t> shownLevels_;
  std::vector<std::uint8_t> shownLevelsBefore_;
  Refresh lastRefresh_;
  bool started_ = false;
  bool powered_ = false;
  bool busy_ = false;
  std::uint64_t busyUntilUs_ = 0;
  std::uint32_t busySinceTrace_ = 0;  // Trace time the refresh in progress began.
  core::SpanId busySpan_{};
  std::uint32_t busySpanArg_ = 0;
  int refreshCount_ = 0;
};

// The desktop's panel, as what it is: the one SystemPlaneController() hands out.
SimDisplay& SystemSimDisplay() noexcept;

}  // namespace bn::hw
