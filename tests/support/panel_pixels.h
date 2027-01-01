#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <utility>

#include "core/display.h"

// Plain versions of how a panel stores a page's pixels, one pixel at a time.
// The tests compare the drawing code with them.

namespace bn::test {

inline constexpr std::array kPanelTurns{core::PanelTurn::kNone, core::PanelTurn::kHalf, core::PanelTurn::kClockwise,
                                        core::PanelTurn::kAnticlockwise};

// Returns the column and the row of the panel's pixel that shows pixel (x, y)
// of a page of `width` by `height` pixels.
inline std::pair<std::size_t, std::size_t> OnPanel(core::PanelTurn turn, std::size_t width, std::size_t height,
                                                   std::size_t x, std::size_t y) {
  switch (turn) {
    case core::PanelTurn::kNone:
      return {x, y};
    case core::PanelTurn::kHalf:
      return {width - 1 - x, height - 1 - y};
    case core::PanelTurn::kClockwise:
      return {y, width - 1 - x};
    case core::PanelTurn::kAnticlockwise:
      return {height - 1 - y, x};
  }
  return {x, y};
}

// Returns whether a plane with the given rule sets the bit of a pixel of
// `level`, from 0 for black to 3 for white.
inline bool InPlane(core::PlaneRule rule, std::uint32_t level) {
  switch (rule) {
    case core::PlaneRule::kWhite:
      return level == 3;
    case core::PlaneRule::kLight:
      return level == 2 || level == 3;
    case core::PlaneRule::kDarkGray:
      return level == 1;
    case core::PlaneRule::kEitherGray:
      return level == 1 || level == 2;
  }
  return false;
}

}  // namespace bn::test
