#pragma once

#include <algorithm>
#include <cstdint>

#include "core/light.h"

// Mixes the cool and the warm color of a front light, as Metalio's own firmware
// does on the E-Ink 4 Plus (THIRD_PARTY.md). At half warmth, each color shines
// at the level that the reader set. Toward full warmth, the cool color dims
// until it is off. Toward no warmth, the warm color dims until it is off. So
// the light is twice as bright at half warmth as at either end.
//
// A PWM duty sets the current of each color's LED driver. A color with a share
// of a level above 0 gets a duty of at least 1, so that the lowest position
// of the slider above 0 still lights it.

namespace bn::hw {

struct LightDuties {
  std::uint32_t cool = 0;
  std::uint32_t warm = 0;

  bool operator==(const LightDuties&) const = default;
};

// The share of a color that shines at the whole level. Shares are in
// hundredths.
constexpr std::uint32_t kShareWhole = 100;

// Return each color's share of the level at `warmth`.
constexpr std::uint32_t CoolShare(std::uint8_t warmth) noexcept {
  const std::uint32_t cool = core::kWarmthMost - std::min(warmth, core::kWarmthMost);
  return std::min(kShareWhole, 2 * cool * kShareWhole / core::kWarmthMost);
}
constexpr std::uint32_t WarmShare(std::uint8_t warmth) noexcept {
  const std::uint32_t warm = std::min(warmth, core::kWarmthMost);
  return std::min(kShareWhole, 2 * warm * kShareWhole / core::kWarmthMost);
}

// Returns the duty for `share` hundredths of `thousandths` of a color's full
// current, rounded to the nearest. `full` is the duty at the full current.
constexpr std::uint32_t DutyOf(std::uint16_t thousandths, std::uint32_t share, std::uint32_t full) noexcept {
  const std::uint64_t level = std::min(thousandths, core::kLightWhole);
  if (level == 0 || share == 0 || full == 0) {
    return 0;
  }
  const std::uint64_t whole = std::uint64_t{core::kLightWhole} * kShareWhole;
  const std::uint64_t duty = ((std::uint64_t{full} * level * std::min(share, kShareWhole)) + (whole / 2)) / whole;
  return static_cast<std::uint32_t>(std::max<std::uint64_t>(duty, 1));
}

// Returns the duties of both colors at a level of `thousandths` and at
// `warmth`.
constexpr LightDuties MixLight(std::uint16_t thousandths, std::uint8_t warmth, std::uint32_t full) noexcept {
  return {.cool = DutyOf(thousandths, CoolShare(warmth), full), .warm = DutyOf(thousandths, WarmShare(warmth), full)};
}

}  // namespace bn::hw
