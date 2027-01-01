#include "desktop/panel_view.h"

#include <algorithm>
#include <utility>

#include "desktop/panel_ghosts.h"

namespace bn::hw {

RefreshStage StageAt(const SimDisplay::Refresh& refresh, std::uint64_t nowUs) noexcept {
  if (nowUs >= refresh.doneUs) {
    return RefreshStage::kAfter;
  }
  const std::uint64_t length = refresh.doneUs - refresh.startUs;
  const std::uint64_t into = nowUs > refresh.startUs ? nowUs - refresh.startUs : 0;
  if (refresh.gray) {
    return RefreshStage::kBefore;
  }
  switch (refresh.mode) {
    case core::RefreshMode::kFast:
      return RefreshStage::kBefore;
    case core::RefreshMode::kHalf:
      return into * 2 < length ? RefreshStage::kBlack : RefreshStage::kWhite;
    case core::RefreshMode::kFull:
      break;
  }
  if (into * 3 < length) {
    return RefreshStage::kInverted;
  }
  return into * 3 < length * 2 ? RefreshStage::kBlack : RefreshStage::kWhite;
}

const char* TitleFor(RefreshStage stage, const SimDisplay::Refresh& refresh, bool asleep) noexcept {
  if (stage == RefreshStage::kAfter) {
    return asleep ? "Biblionaut (asleep)" : "Biblionaut";
  }
  if (refresh.gray) {
    return "Biblionaut (gray pass)";
  }
  switch (refresh.mode) {
    case core::RefreshMode::kFast:
      return "Biblionaut (fast refresh)";
    case core::RefreshMode::kHalf:
      return "Biblionaut (half refresh)";
    case core::RefreshMode::kFull:
      break;
  }
  return "Biblionaut (full refresh)";
}

PanelView::PanelView(core::DisplaySize panel, ReadingTurn reading, ViewTurn turn)
    : panel_(panel),
      reading_(reading),
      turn_(turn),
      pixels_(static_cast<std::size_t>(panel.width) * panel.height, kWhite),
      paintedTurn_(turn) {}

unsigned PanelView::QuarterTurns() const noexcept {
  return turn_ == ViewTurn::kAsRead ? unsigned{std::to_underlying(reading_)} : 0;
}

core::DisplaySize PanelView::Size() const noexcept {
  if (QuarterTurns() % 2 == 1) {
    return core::DisplaySize{.width = panel_.height, .height = panel_.width};
  }
  return panel_;
}

bool PanelView::Update(const SimDisplay& display, std::uint64_t nowUs) {
  const RefreshStage stage = StageAt(display.LastRefresh(), nowUs);
  if (painted_ && stage == stage_ && display.RefreshCount() == refreshCount_ && turn_ == paintedTurn_ &&
      ghosts_ == paintedGhosts_) {
    return false;
  }
  switch (stage) {
    case RefreshStage::kBefore:
      Paint(display.ShownLevelsBefore(), display.Levels(),
            ghosts_ ? display.GhostsBefore() : std::span<const std::uint16_t>{});
      break;
    case RefreshStage::kInverted:
      PaintInverted(display.ShownLevelsBefore(), display.Levels());
      break;
    case RefreshStage::kBlack:
      Fill(kBlack);
      break;
    case RefreshStage::kWhite:
      Fill(kWhite);
      break;
    case RefreshStage::kAfter:
      Paint(display.ShownLevels(), display.Levels(), ghosts_ ? display.Ghosts() : std::span<const std::uint16_t>{});
      break;
  }
  painted_ = true;
  stage_ = stage;
  refreshCount_ = display.RefreshCount();
  paintedTurn_ = turn_;
  paintedGhosts_ = ghosts_;
  return true;
}

namespace {

// Returns an opaque pixel with the same value in red, green, and blue.
std::uint32_t PixelOf(std::uint8_t gray) noexcept {
  const std::uint32_t part = gray;
  return 0xFF000000U | (part << 16U) | (part << 8U) | part;
}

}  // namespace

std::size_t PanelView::PlaceOf(std::size_t x, std::size_t y) const noexcept {
  const std::size_t width = panel_.width;
  const std::size_t height = panel_.height;
  // For a quarter-turn clockwise, the new column is the old row, counted from
  // the right, and the new row is the old column. A half turn counts both the
  // row and the column from the opposite side. For a quarter-turn
  // counterclockwise, the new column is the old row, and the new row is the old
  // column, counted from the bottom.
  switch (QuarterTurns()) {
    case 1:
      return (x * height) + (height - 1 - y);
    case 2:
      return ((height - 1 - y) * width) + (width - 1 - x);
    case 3:
      return ((width - 1 - x) * height) + y;
    default:
      return (y * width) + x;
  }
}

void PanelView::Paint(std::span<const std::uint8_t> shownLevels, std::uint32_t levels,
                      std::span<const std::uint16_t> ghosts) {
  for (std::size_t y = 0; y < panel_.height; ++y) {
    for (std::size_t x = 0; x < panel_.width; ++x) {
      const std::size_t at = (y * panel_.width) + x;
      pixels_[PlaceOf(x, y)] = PixelOf(GrayShown(shownLevels[at], levels, ghosts.empty() ? 0U : ghosts[at]));
    }
  }
}

void PanelView::PaintInverted(std::span<const std::uint8_t> shownLevels, std::uint32_t levels) {
  const std::uint32_t top = levels > 1 ? levels - 1 : 1;
  for (std::size_t y = 0; y < panel_.height; ++y) {
    for (std::size_t x = 0; x < panel_.width; ++x) {
      const std::uint32_t level = std::min<std::uint32_t>(shownLevels[(y * panel_.width) + x], top);
      pixels_[PlaceOf(x, y)] = PixelOf(GrayShown(top - level, levels, 0));
    }
  }
}

void PanelView::Fill(std::uint32_t pixel) { std::ranges::fill(pixels_, pixel); }

}  // namespace bn::hw
