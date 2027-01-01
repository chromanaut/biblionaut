#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "core/display.h"
#include "desktop/device_profile.h"

// Simulates the traces of earlier pictures that a real panel shows.

namespace bn::hw {

// Computes the ghost of each pixel: how much darker it looks than its level,
// after the refreshes that the panel has made. The strengths come from the
// device's profile (GhostStrengths), and most of them are guesses
// (docs/panel-and-buttons.md, Ghosts).
//
//   - A fast refresh adds to the ghost of a pixel that it makes lighter, by
//     less each time, up to a limit. A pixel that stays white keeps its ghost,
//     or loses a part of it on a panel that drives such pixels. A black pixel
//     keeps its ghost, which shows when the pixel is white again.
//   - A gray pass makes a gray darker if the pixel was already black before the
//     refresh that the pass follows. So black text shows through a picture that
//     is drawn over it.
//   - A half or full refresh clears every ghost.
//
// The model leaves out light marks inside black, streaks along the panel's
// lines, and the effect of temperature. The levels in SimDisplay stay exact.
class PanelGhosts {
 public:
  // Constructs the ghosts of a panel of `pixels` pixels. Every pixel starts
  // without one.
  PanelGhosts(const GhostStrengths& strengths, std::size_t pixels);

  // Updates the ghosts after a refresh of `mode` that changed the panel from
  // the levels `before` to the levels `after`. Each has one byte per pixel,
  // from 0 for black to `white` for white.
  void AfterRefresh(core::RefreshMode mode, std::span<const std::uint8_t> before, std::span<const std::uint8_t> after,
                    std::uint8_t white) noexcept;
  // Updates the ghosts after a gray pass, in the same way. It uses the levels
  // that the panel showed before the last AfterRefresh().
  void AfterGrayPass(std::span<const std::uint8_t> before, std::span<const std::uint8_t> after) noexcept;

  // Return the ghost of each pixel, in parts of kGhostWhole: the current one,
  // and the one before the last refresh or gray pass.
  std::span<const std::uint16_t> Now() const noexcept { return now_; }
  std::span<const std::uint16_t> Before() const noexcept { return before_; }

 private:
  GhostStrengths strengths_;
  // The ghost that each pixel carries from page to page, even while a black
  // pixel hides it.
  std::vector<std::uint16_t> carried_;
  std::vector<std::uint16_t> now_;
  std::vector<std::uint16_t> before_;
  // Whether each pixel was black before the last refresh, if that refresh was
  // fast.
  std::vector<std::uint8_t> wasBlack_;
};

// Returns the gray of a pixel at `level` of `levels` with `ghost`, from 0 for
// black to 255 for white. The levels are evenly spaced.
std::uint8_t GrayShown(std::uint32_t level, std::uint32_t levels, std::uint32_t ghost) noexcept;

}  // namespace bn::hw
