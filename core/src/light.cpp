#include "core/light.h"

#include <algorithm>
#include <cstdint>

namespace bn::core {

std::uint16_t LightAt(std::uint8_t position) noexcept {
  if (position == 0) {
    return 0;
  }
  const std::uint32_t at = std::min(position, kLightMost);
  constexpr std::uint32_t kMostSquared = std::uint32_t{kLightMost} * kLightMost;
  // Rounded to the nearest thousandth.
  const std::uint32_t thousandths = ((at * at * kLightWhole) + (kMostSquared / 2)) / kMostSquared;
  return static_cast<std::uint16_t>(std::max<std::uint32_t>(thousandths, 1));
}

std::uint8_t LightPosition(std::uint16_t thousandths) noexcept {
  std::uint8_t best = 0;
  std::uint32_t bestOff = thousandths;
  for (std::uint32_t position = 1; position <= kLightMost; ++position) {
    const std::uint16_t light = LightAt(static_cast<std::uint8_t>(position));
    const std::uint32_t off = light > thousandths ? light - thousandths : thousandths - light;
    if (off < bestOff) {
      bestOff = off;
      best = static_cast<std::uint8_t>(position);
    }
  }
  return best;
}

}  // namespace bn::core
