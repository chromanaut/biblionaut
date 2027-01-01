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

// The desktop's replacement for the e-ink panel.

namespace bn::hw {

// Encodes a picture of `size` as an uncompressed PNG file with 1 bit per pixel.
// `rows` has the format of hw::PlaneController::WriteRows().
std::vector<std::uint8_t> EncodePng(core::DisplaySize size, std::span<const std::uint8_t> rows);

// Encodes a picture of `size` in four levels as an uncompressed PNG file with 2
// bits per pixel. `levels` has one byte per pixel, from 0 for black to 3 for
// white, row after row.
std::vector<std::uint8_t> EncodeFourLevelPng(core::DisplaySize size, std::span<const std::uint8_t> levels);

// Simulates a device's panel and its controller. It has the size of the
// device's panel, and computes what the panel shows after each refresh. A
// refresh takes as long as on the device, and the simulation rejects work until
// the refresh ends. If the controller's image of what the panel shows is wrong,
// or code relies on what it wrote before a switch-off, a fast refresh leaves the
// same wrong pixels as on a device. docs/panel-and-buttons.md (Desktop
// simulation) explains the simulation.
//
// A panel of planes is a PlaneController (hw/plane_controller.h), and keeps its
// planes by swapping or by copying, as the device does. A fast refresh leaves a
// pixel alone if both planes hold white, and drives every other pixel to its
// value in the new-image plane. If the panel has grays, the gray pass moves a
// pixel that the old-image plane marks two levels toward white, or one level if
// the new-image plane marks it too. The planes do not swap in a gray pass here,
// and no test on a device has shown what they do there.
//
// A panel of levels, as on the T5, is a LevelController (AsLevelController()),
// and keeps the image shown and the next image in four levels. A half or full
// refresh drives every pixel to its level in the next image. A fast refresh
// drives only the pixels whose levels in the two images differ. After each
// refresh, the next image becomes the image shown. Start() makes both images
// white, but does not change what the panel shows.
//
// Each kind of panel rejects the calls that only the other kind's interface has.
class SimDisplay final : public hw::PlaneController {
 public:
  // Simulates the panel of `device`. `clock` and `device` must outlive this
  // object. If `outputPrefix` is not empty, this saves the picture after each
  // refresh as <outputPrefix>-001.png, -002.png, and so on. `speed` divides the
  // device's times, for tests that cannot wait as long as a real panel takes.
  SimDisplay(core::Clock& clock, const DeviceProfile& device, std::string outputPrefix, std::uint32_t speed = 1);
  ~SimDisplay() = default;
  // AsLevelController() returns an object that refers to this one, so it cannot
  // be copied or moved.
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
  // Returns the interface to a panel of levels (hw/level_controller.h). It
  // forwards its calls to NextImage() and StartRefresh(mode) below, and to
  // Start(), Busy(), and Sleep().
  hw::LevelController& AsLevelController() noexcept { return levelSide_; }
  // For a panel of levels: its next image, and its refresh.
  std::span<std::uint8_t> NextImage() noexcept;
  [[nodiscard]] bool StartRefresh(core::RefreshMode mode) noexcept;
  bool Busy() noexcept override;
  [[nodiscard]] bool PowerOff() noexcept override;
  [[nodiscard]] bool Sleep() noexcept override;
  void Stop() noexcept override;

  // Returns what the panel shows after the refresh in progress, if any, in the
  // format of WriteRows(). A gray counts as black.
  std::span<const std::uint8_t> Shown() const noexcept { return shown_; }
  // Returns the level of each pixel, one byte per pixel, row after row, from 0
  // for black to Levels() - 1 for white.
  std::span<const std::uint8_t> ShownLevels() const noexcept { return shownLevels_; }

  // The last refresh: its kind, and the times at which it began and finished
  // the picture, by the clock, with `speed` applied. A switch-off after it
  // keeps the panel busy for longer, but does not change the picture. Before
  // the first refresh, LastRefresh() returns a refresh that ended at 0.
  struct Refresh {
    core::RefreshMode mode = core::RefreshMode::kFull;
    bool gray = false;  // Whether this is the gray pass, and not a refresh of `mode`.
    std::uint64_t startUs = 0;
    std::uint64_t doneUs = 0;
  };
  const Refresh& LastRefresh() const noexcept { return lastRefresh_; }
  // Return what the panel showed before the last refresh.
  std::span<const std::uint8_t> ShownBefore() const noexcept { return shownBefore_; }
  std::span<const std::uint8_t> ShownLevelsBefore() const noexcept { return shownLevelsBefore_; }

  // Starts to compute the ghosts of earlier pictures (PanelGhosts), which takes
  // time at every refresh. Before this call, Ghosts() and GhostsBefore() return
  // empty spans. The ghosts do not change the levels above.
  void KeepGhosts();
  // Calls KeepGhosts(), and includes the ghosts in the saved pictures, at 8
  // bits per pixel.
  void SaveGhosts();
  // Return how much darker each pixel looks than its level, in parts of
  // kGhostWhole, after and before the last refresh.
  std::span<const std::uint16_t> Ghosts() const noexcept;
  std::span<const std::uint16_t> GhostsBefore() const noexcept;

  // Returns the contents of the memory that has the role `plane`.
  std::span<const std::uint8_t> Plane(hw::DisplayPlane plane) const noexcept;
  int RefreshCount() const noexcept { return refreshCount_; }
  bool Started() const noexcept { return started_; }
  bool Powered() const noexcept { return powered_; }

 private:
  void SavePicture();
  // Returns a PNG file of what the panel shows, with its ghosts after
  // SaveGhosts().
  std::vector<std::uint8_t> Picture() const;
  // Sets the levels of the pixels that a refresh drove. `driven` has a set bit
  // for each, and `rows` has its new value, black or white.
  void ShowLevels(std::span<const std::uint8_t> rows, std::span<const std::uint8_t> driven) noexcept;
  // On a panel that copies, copies the new image into the old, as every refresh
  // does.
  void KeepAfterRefresh() noexcept;
  // Returns whether this is a panel of planes, and not of levels.
  bool OfPlanes() const noexcept { return device_.config.traits.kind == PanelKind::kPlanes; }
  void Finish(std::uint64_t durationUs, core::SpanId span, hw::AfterRefresh after, Refresh refresh);
  // Return the memory that has the role `plane`.
  std::vector<std::uint8_t>& Memory(hw::DisplayPlane plane) noexcept;
  const std::vector<std::uint8_t>& Memory(hw::DisplayPlane plane) const noexcept;
  void BeginBusy(std::uint64_t durationUs, core::SpanId span, std::uint32_t argument) noexcept;

  core::Clock& clock_;
  const DeviceProfile& device_;
  std::string outputPrefix_;
  std::uint32_t speed_;
  // The controller's two memories, and the index of the memory that is the
  // new-image plane. The other is the old-image plane.
  std::array<std::vector<std::uint8_t>, 2> memory_;
  std::size_t newIs_ = 0;
  std::vector<std::uint8_t> shown_;
  std::vector<std::uint8_t> shownBefore_;
  std::vector<std::uint8_t> shownLevels_;
  std::vector<std::uint8_t> shownLevelsBefore_;
  // For a panel of levels: the image shown and the next image
  // (hw/level_frames.h).
  std::vector<std::uint8_t> shownImage_;
  std::vector<std::uint8_t> next_;
  std::optional<PanelGhosts> ghosts_;  // Empty until KeepGhosts().
  bool savesGhosts_ = false;
  Refresh lastRefresh_;
  bool started_ = false;
  bool powered_ = false;
  bool busy_ = false;
  std::uint64_t busyUntilUs_ = 0;
  std::uint32_t busySinceTrace_ = 0;  // The trace time at which the panel became busy.
  core::SpanId busySpan_{};
  std::uint32_t busySpanArg_ = 0;
  int refreshCount_ = 0;

  // The panel as a LevelController. It forwards each call to the panel.
  class LevelSide final : public hw::LevelController {
   public:
    explicit LevelSide(SimDisplay& panel) noexcept : panel_(panel) {}
    core::DisplaySize Size() const noexcept override { return panel_.Size(); }
    core::PanelTurn ReadingTurn() const noexcept override { return panel_.ReadingTurn(); }
    [[nodiscard]] bool Start() noexcept override { return panel_.Start(); }
    std::span<std::uint8_t> NextImage() noexcept override { return panel_.NextImage(); }
    [[nodiscard]] bool StartRefresh(core::RefreshMode mode) noexcept override { return panel_.StartRefresh(mode); }
    bool Busy() noexcept override { return panel_.Busy(); }
    // In the simulation, every refresh reaches the panel in full.
    bool LastSent() const noexcept override { return true; }
    [[nodiscard]] bool Sleep() noexcept override { return panel_.Sleep(); }

   private:
    SimDisplay& panel_;
  };
  LevelSide levelSide_{*this};
};

// Returns the desktop's panel with its concrete type. SystemPlaneController()
// returns the same object, and SystemDisplay() uses it
// (hw/desktop/display.cpp).
SimDisplay& SystemSimDisplay() noexcept;

}  // namespace bn::hw
