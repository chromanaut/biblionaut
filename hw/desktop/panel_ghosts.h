#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include "core/display.h"
#include "desktop/device_profile.h"

// The traces of earlier pictures that a real panel shows, simulated.

namespace bn::hw {

// Works out how much darker each pixel of a panel looks than its level, from
// the refreshes that the panel has made.
//
//  - A fast refresh leaves a pixel that it makes lighter a little too dark. The
//    trace grows each time that happens, by less each time, up to a limit. A
//    pixel that stays white keeps its trace, because most panels do not drive
//    it; on a panel that does, the trace fades. A black pixel keeps its trace
//    too, and shows it once it is white again.
//  - A gray pass makes a darker gray of a pixel that was black before the
//    refresh that the pass follows than of one that the refresh made black. So
//    black text shows through a picture drawn over it.
//  - A half or a full refresh drives every pixel through black and white, and
//    clears every trace.
//
// How strong each effect is comes from the device's profile. A real panel has
// traces that this leaves out: light marks inside black, streaks along the
// panel's lines, and the effect of temperature.
//
// It changes nothing in the picture itself: SimDisplay's levels stay exact.
class PanelGhosts {
 public:
  // The ghosts of a panel of `pixels` pixels that starts with none.
  PanelGhosts(const GhostStrengths& strengths, std::size_t pixels);

  // Follows a refresh of `mode` that took the panel from the levels `before` to
  // the levels `after`: one byte per pixel, 0 for black, `white` for white.
  void AfterRefresh(core::RefreshMode mode, std::span<const std::uint8_t> before, std::span<const std::uint8_t> after,
                    std::uint8_t white) noexcept;
  // Follows a gray pass in the same way. It uses what the panel showed before
  // the last AfterRefresh().
  void AfterGrayPass(std::span<const std::uint8_t> before, std::span<const std::uint8_t> after) noexcept;

  // How much darker each pixel looks than its level, in parts of kGhostWhole,
  // now and before the last refresh or gray pass.
  std::span<const std::uint16_t> Now() const noexcept { return now_; }
  std::span<const std::uint16_t> Before() const noexcept { return before_; }

 private:
  GhostStrengths strengths_;
  // What each pixel carries from page to page, seen or not.
  std::vector<std::uint16_t> carried_;
  std::vector<std::uint16_t> now_;
  std::vector<std::uint16_t> before_;
  // Whether each pixel was black before the last refresh, if that was fast.
  std::vector<std::uint8_t> wasBlack_;
};

// The gray of a pixel at `level` of `levels` with `ghost`, from 0 for black to
// 255 for white. The levels are evenly spaced.
std::uint8_t GrayShown(std::uint32_t level, std::uint32_t levels, std::uint32_t ghost) noexcept;

}  // namespace bn::hw
