#pragma once

#include <cstdint>
#include <span>
#include <vector>

#include "core/display.h"
#include "desktop/device_profile.h"
#include "desktop/sim_display.h"

// What a window on the desktop shows of the simulated panel.

namespace bn::hw {

// Which way up the panel is shown.
enum class ViewTurn : std::uint8_t {
  // In reading orientation: the panel turned by the device's ReadingTurn. On
  // an X4 that is a quarter-turn clockwise, so the panel's rows run down the
  // window, with the first row on the right.
  kAsRead = 0,
  // In the panel's own orientation, like the pictures that BN_DISPLAY_OUT
  // saves.
  kAsPanel = 1,
};

// How far a refresh has progressed, as the window shows it. A real panel
// drives its pixels through its own sequence, which this does not copy. The
// stages only show that a full or a half refresh flashes and takes time, and
// when the new picture appears.
enum class RefreshStage : std::uint8_t {
  kBefore = 0,    // The earlier picture: during a fast refresh or a gray pass, until it ends.
  kInverted = 1,  // The earlier picture, black and white swapped: the first third of a full refresh.
  kBlack = 2,     // All black: the second third of a full refresh, the first half of a half refresh.
  kWhite = 3,     // All white: the rest of either.
  kAfter = 4,     // What the panel shows once the refresh is over.
};

// The stage `refresh` is at, at `nowUs`.
RefreshStage StageAt(const SimDisplay::Refresh& refresh, std::uint64_t nowUs) noexcept;

// The picture a window shows: what the panel looks like at one moment,
// turned, at 32 bits per pixel.
class PanelView {
 public:
  // A white pixel, and a black one: 0xAARRGGBB, opaque.
  static constexpr std::uint32_t kWhite = 0xFFFFFFFF;
  static constexpr std::uint32_t kBlack = 0xFF000000;

  // A view of a panel of size `panel`, given in the panel's own orientation,
  // on a device that is read with the panel turned by `reading`.
  PanelView(core::DisplaySize panel, ReadingTurn reading, ViewTurn turn = ViewTurn::kAsRead);

  // The picture's width and height.
  core::DisplaySize Size() const noexcept;
  ViewTurn Turn() const noexcept { return turn_; }
  // Takes effect at the next Update().
  void SetTurn(ViewTurn turn) noexcept { turn_ = turn; }

  // Brings the picture up to date with what `display` looks like at `nowUs`.
  // Returns true if the picture changed, or its turn did.
  bool Update(const SimDisplay& display, std::uint64_t nowUs);

  // The rows of a picture of Size(), top to bottom. Each pixel is kWhite,
  // kBlack, or, on a panel that shows grays, one of the grays between them.
  std::span<const std::uint32_t> Pixels() const noexcept { return pixels_; }
  // The stage of the last refresh that the picture shows.
  RefreshStage Stage() const noexcept { return stage_; }

 private:
  // Paints a picture of the panel's levels, one byte per pixel (SimDisplay::
  // ShownLevels()), with black and white swapped if `inverted`.
  void Paint(std::span<const std::uint8_t> shownLevels, std::uint32_t levels, bool inverted);
  void Fill(std::uint32_t pixel);

  // Quarter-turns clockwise from the panel's own orientation to the one shown.
  unsigned QuarterTurns() const noexcept;

  core::DisplaySize panel_;
  ReadingTurn reading_;
  ViewTurn turn_;
  std::vector<std::uint32_t> pixels_;
  // What the picture was last painted from, so that Update() can determine
  // whether anything has changed since. `painted_` is false until the first
  // painting.
  bool painted_ = false;
  int refreshCount_ = 0;
  RefreshStage stage_ = RefreshStage::kAfter;
  ViewTurn paintedTurn_ = ViewTurn::kAsRead;
};

}  // namespace bn::hw
