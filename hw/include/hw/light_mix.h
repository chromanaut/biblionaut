#pragma once

#include <algorithm>
#include <cstdint>

#include "core/light.h"

// How a light of two colors, cool and warm, mixes them at a warmth
// (core/light.h), as Metalio's own firmware mixes the E-Ink 4 Plus's
// (THIRD_PARTY.md). At half warmth both colors light at the level set.
// Toward all warm the cool color dims, to nothing at the end, and toward all
// cool the warm one does. So the light is brightest at half warmth, where it
// is twice as bright as at either end.
//
// Each color's LED driver takes a PWM whose duty sets its current. `full` is
// the duty at a color's full current, which the light's level and the
// color's share scale, rounded to the nearest. A color with a share of a
// level above 0 gets a duty of at least 1, so that no position of a slider
// above 0 leaves it dark.

namespace bn::hw {

// The duty of each color's PWM.
struct LightDuties {
  std::uint32_t cool = 0;
  std::uint32_t warm = 0;

  bool operator==(const LightDuties&) const = default;
};

// The share of the level, in hundredths, that the cool color and the warm
// one light at `warmth`, at most core::kWarmthMost.
constexpr std::uint32_t kShareWhole = 100;
constexpr std::uint32_t CoolShare(std::uint8_t warmth) noexcept {
  const std::uint32_t cool = core::kWarmthMost - std::min(warmth, core::kWarmthMost);
  return std::min(kShareWhole, 2 * cool * kShareWhole / core::kWarmthMost);
}
constexpr std::uint32_t WarmShare(std::uint8_t warmth) noexcept {
  const std::uint32_t warm = std::min(warmth, core::kWarmthMost);
  return std::min(kShareWhole, 2 * warm * kShareWhole / core::kWarmthMost);
}

// The duty that lights a color at `share` hundredths of `thousandths` of its
// full current, where `full` is the duty at its full current.
constexpr std::uint32_t DutyOf(std::uint16_t thousandths, std::uint32_t share, std::uint32_t full) noexcept {
  const std::uint64_t level = std::min(thousandths, core::kLightWhole);
  if (level == 0 || share == 0 || full == 0) {
    return 0;
  }
  const std::uint64_t whole = std::uint64_t{core::kLightWhole} * kShareWhole;
  const std::uint64_t duty = ((std::uint64_t{full} * level * std::min(share, kShareWhole)) + (whole / 2)) / whole;
  return static_cast<std::uint32_t>(std::max<std::uint64_t>(duty, 1));
}

// The duties of both colors at `thousandths` of the light's full current and
// at `warmth`.
constexpr LightDuties MixLight(std::uint16_t thousandths, std::uint8_t warmth, std::uint32_t full) noexcept {
  return {.cool = DutyOf(thousandths, CoolShare(warmth), full), .warm = DutyOf(thousandths, WarmShare(warmth), full)};
}

}  // namespace bn::hw
