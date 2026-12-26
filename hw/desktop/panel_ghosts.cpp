#include "desktop/panel_ghosts.h"

#include <algorithm>

namespace bn::hw {

namespace {

// `amount` times `part` of `whole`, rounded to the nearest.
constexpr std::uint32_t PartOf(std::uint32_t amount, std::uint32_t part, std::uint32_t whole) noexcept {
  return whole == 0 ? 0 : ((amount * part) + (whole / 2)) / whole;
}

}  // namespace

PanelGhosts::PanelGhosts(const GhostStrengths& strengths, std::size_t pixels)
    : strengths_(strengths), carried_(pixels, 0), now_(pixels, 0), before_(pixels, 0), wasBlack_(pixels, 0) {}

void PanelGhosts::AfterRefresh(core::RefreshMode mode, std::span<const std::uint8_t> before,
                               std::span<const std::uint8_t> after, std::uint8_t white) noexcept {
  before_ = now_;
  if (mode != core::RefreshMode::kFast) {
    std::fill(carried_.begin(), carried_.end(), std::uint16_t{0});
    std::fill(now_.begin(), now_.end(), std::uint16_t{0});
    std::fill(wasBlack_.begin(), wasBlack_.end(), std::uint8_t{0});
    return;
  }
  for (std::size_t i = 0; i < now_.size(); ++i) {
    const std::uint8_t was = before[i];
    const std::uint8_t is = after[i];
    std::uint32_t carried = carried_[i];
    if (is > was) {
      carried += PartOf(strengths_.limit - carried, strengths_.first, strengths_.limit);
    } else if (is == white) {
      carried -= PartOf(carried, strengths_.fade, kGhostWhole);
    }
    carried_[i] = static_cast<std::uint16_t>(carried);
    // A gray that the refresh left alone looks as it did.
    if (is != was || is == 0 || is == white) {
      now_[i] = carried_[i];
    }
    wasBlack_[i] = was == 0 ? 1 : 0;
  }
}

void PanelGhosts::AfterGrayPass(std::span<const std::uint8_t> before, std::span<const std::uint8_t> after) noexcept {
  before_ = now_;
  for (std::size_t i = 0; i < now_.size(); ++i) {
    if (after[i] != before[i] && wasBlack_[i] != 0) {
      now_[i] = std::max(carried_[i], strengths_.grayAfterBlack);
    }
  }
}

std::uint8_t GrayShown(std::uint32_t level, std::uint32_t levels, std::uint32_t ghost) noexcept {
  const std::uint32_t top = levels > 1 ? levels - 1 : 1;
  const std::uint32_t gray = (std::min(level, top) * 255) / top;
  return static_cast<std::uint8_t>(gray - PartOf(gray, std::min<std::uint32_t>(ghost, kGhostWhole), kGhostWhole));
}

}  // namespace bn::hw
