#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "core/clock.h"
#include "core/display.h"
#include "core/trace.h"
#include "desktop/device_profile.h"
#include "desktop/panel_ghosts.h"
#include "device_traits.h"
#include "hw/level_controller.h"
#include "hw/plane_controller.h"

// The desktop's stand-in for the e-ink panel.

namespace bn::hw {

// Encodes a picture of `size`, with rows as hw::PlaneController::WriteRows()
// accepts them, as the bytes of a PNG file: 1 bit per pixel, not compressed.
std::vector<std::uint8_t> EncodePng(core::DisplaySize size, std::span<const std::uint8_t> rows);

// Encodes a picture of `size` in four levels, one byte per pixel from 0 for
// black to 3 for white, row after row, as the bytes of a PNG file: 2 bits
// per pixel, not compressed.
std::vector<std::uint8_t> EncodeFourLevelPng(core::DisplaySize size, std::span<const std::uint8_t> levels);

// Behaves like a device's panel as far as the code driving it can tell: it
// has the device's size, keeps the two planes, rejects work while a refresh
// is "running" (for as long as the device's refresh takes), and computes
// what the panel would show afterwards. A fast refresh leaves alone the
// pixels where both planes hold white, and drives the rest to the value in
// the new-image plane. It keeps its planes the way the device does
// (core/display.h):
//
//  - swapping, as on the X4: after a fast refresh the two planes have
//    swapped places, and switching the drive voltages off puts them back in
//    their original places;
//  - copying, as on the X3: every refresh copies the new image into the
//    old-image plane, and switching off changes nothing.
//
// A device whose panel has grays (its profile's levels are 4) also accepts
// the gray pass, as core/display.h describes it: the pass moves a pixel that
// the old-image plane marks two levels toward white, or one level where the
// new-image plane marks it as well. Nobody has read back from a device
// whether the planes swap places in a gray pass; here they do not.
//
// So code that lets the old-image plane fall out of step with the panel, or
// that relies on what it wrote before a switch-off, gets the same wrong
// pixels here that it would on a device.
//
// A device whose panel is of levels (its profile's kind, as on the T5) is
// driven as a LevelController instead (AsLevelController()), and keeps the
// image shown and the next image in four levels. A half or a full refresh
// drives every pixel to its level in the next image, grays included. A fast
// refresh drives only the pixels whose level in the next image differs from
// their level in the image shown, and leaves the rest as the panel shows
// them, right or wrong. Every refresh is sent, and after each one the image
// shown becomes the next image. Start() makes both images white, whatever
// the panel shows. So code that requests a fast refresh while the image
// shown differs from what the panel shows gets the same wrong pixels here
// that it would on a T5. Each kind rejects the other kind's calls, because a
// device of one kind has none of the other kind's interface.
class SimDisplay final : public hw::PlaneController {
 public:
  // Simulates the panel of `device`, which must outlive this object. If
  // `outputPrefix` is not empty, saves the picture after each refresh as
  // <outputPrefix>-001.png, -002.png, and so on. `speed` divides the
  // device's times, for tests that cannot wait as long as a real panel
  // takes.
  SimDisplay(core::Clock& clock, const DeviceProfile& device, std::string outputPrefix, std::uint32_t speed = 1);
  ~SimDisplay() = default;
  // It hands out a LevelController that refers to it.
  SimDisplay(const SimDisplay&) = delete;
  SimDisplay& operator=(const SimDisplay&) = delete;
  SimDisplay(SimDisplay&&) = delete;
  SimDisplay& operator=(SimDisplay&&) = delete;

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
  // The panel as code drives a panel of levels (hw/level_controller.h). That
  // interface's calls are the ones below, Start(), Busy() and Sleep().
  hw::LevelController& AsLevelController() noexcept { return levelSide_; }
  // A panel of levels' next image, and its refresh.
  std::span<std::uint8_t> NextImage() noexcept;
  [[nodiscard]] bool StartRefresh(core::RefreshMode mode) noexcept;
  bool Busy() noexcept override;
  [[nodiscard]] bool PowerOff() noexcept override;
  [[nodiscard]] bool Sleep() noexcept override;
  void Stop() noexcept override;

  // What the panel shows (once the refresh in progress, if any, is over),
  // in black and white, as WriteRows() accepts rows: a gray counts as black.
  std::span<const std::uint8_t> Shown() const noexcept { return shown_; }
  // The same, one byte per pixel, row after row: each pixel's level, from 0
  // for black to Levels() - 1 for white.
  std::span<const std::uint8_t> ShownLevels() const noexcept { return shownLevels_; }

  // The last refresh: its kind, when it began, and when the picture was
  // finished, in the clock's time and shortened by `speed`. (A switch-off
  // that follows it keeps the panel busy longer, but changes nothing that is
  // shown.) Before the first refresh, this holds a refresh that ended at 0.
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

  // Works out the traces of earlier pictures from now on (PanelGhosts), which
  // takes time at every refresh. Until this is called there are none, and
  // Ghosts() and GhostsBefore() are empty. The levels above are exact either
  // way.
  void KeepGhosts();
  // Also saves each picture with its ghosts, at 8 bits per pixel.
  void SaveGhosts();
  // How much darker each pixel looks than its level, in parts of kGhostWhole,
  // now and before the last refresh.
  std::span<const std::uint16_t> Ghosts() const noexcept;
  std::span<const std::uint16_t> GhostsBefore() const noexcept;

  // The contents of the plane currently in that role.
  std::span<const std::uint8_t> Plane(hw::DisplayPlane plane) const noexcept;
  int RefreshCount() const noexcept { return refreshCount_; }
  bool Started() const noexcept { return started_; }
  bool Powered() const noexcept { return powered_; }

 private:
  void SavePicture();
  // The PNG of what the panel shows, with its ghosts if they are saved.
  std::vector<std::uint8_t> Picture() const;
  // Sets the levels of the pixels that a refresh drove, those where `driven`
  // has a set bit, to the value in `rows`: black, or white.
  void ShowLevels(std::span<const std::uint8_t> rows, std::span<const std::uint8_t> driven) noexcept;
  // Applies what a refresh also leaves in the planes, on a panel that copies.
  void KeepAfterRefresh() noexcept;
  // Whether the panel is of planes, or of levels.
  bool OfPlanes() const noexcept { return device_.config.traits.kind == PanelKind::kPlanes; }
  void Finish(std::uint64_t durationUs, core::SpanId span, hw::AfterRefresh after, Refresh refresh);
  // The memory currently in the role of `plane`.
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
  // A panel of levels' image shown and next image (hw/level_frames.h).
  std::vector<std::uint8_t> shownImage_;
  std::vector<std::uint8_t> next_;
  std::optional<PanelGhosts> ghosts_;  // Once KeepGhosts() has been called.
  bool savesGhosts_ = false;
  Refresh lastRefresh_;
  bool started_ = false;
  bool powered_ = false;
  bool busy_ = false;
  std::uint64_t busyUntilUs_ = 0;
  std::uint32_t busySinceTrace_ = 0;  // Trace time the refresh in progress began.
  core::SpanId busySpan_{};
  std::uint32_t busySpanArg_ = 0;
  int refreshCount_ = 0;

  // The panel as a LevelController: each call forwards to the panel's own.
  class LevelSide final : public hw::LevelController {
   public:
    explicit LevelSide(SimDisplay& panel) noexcept : panel_(panel) {}
    core::DisplaySize Size() const noexcept override { return panel_.Size(); }
    core::PanelTurn ReadingTurn() const noexcept override { return panel_.ReadingTurn(); }
    [[nodiscard]] bool Start() noexcept override { return panel_.Start(); }
    std::span<std::uint8_t> NextImage() noexcept override { return panel_.NextImage(); }
    [[nodiscard]] bool StartRefresh(core::RefreshMode mode) noexcept override { return panel_.StartRefresh(mode); }
    bool Busy() noexcept override { return panel_.Busy(); }
    // Every refresh is sent.
    bool LastSent() const noexcept override { return true; }
    [[nodiscard]] bool Sleep() noexcept override { return panel_.Sleep(); }

   private:
    SimDisplay& panel_;
  };
  LevelSide levelSide_{*this};
};

// The desktop's panel, as its concrete type: the object that
// SystemPlaneController() returns, and the one under SystemDisplay()
// (hw/desktop/display.cpp).
SimDisplay& SystemSimDisplay() noexcept;

}  // namespace bn::hw
