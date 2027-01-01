#pragma once

#include <cstdint>
#include <span>
#include <vector>

#include "core/display.h"
#include "desktop/device_profile.h"
#include "desktop/sim_display.h"

// The picture of the simulated panel in the desktop's window.

namespace bn::hw {

// The orientation in which the window shows the panel.
enum class ViewTurn : std::uint8_t {
  // In reading orientation, with the panel turned by the device's ReadingTurn.
  // On an X4, that is a quarter-turn clockwise, so the panel's rows run down
  // the window, with the first row on the right.
  kAsRead = 0,
  // In the panel's own orientation, as in the pictures that BN_DISPLAY_OUT
  // saves.
  kAsPanel = 1,
};

// The progress of a refresh in the window. A real panel drives its pixels
// through a different sequence. The stages show only that a full or half
// refresh flashes and takes time, and when the new picture appears.
enum class RefreshStage : std::uint8_t {
  kBefore = 0,    // The earlier picture: during a fast refresh or a gray pass, until it ends.
  kInverted = 1,  // The earlier picture, black and white swapped: the first third of a full refresh.
  kBlack = 2,     // All black: the second third of a full refresh, the first half of a half refresh.
  kWhite = 3,     // All white: the rest of a full or half refresh.
  kAfter = 4,     // The picture that the panel shows after the refresh.
};

// Returns the stage of `refresh` at `nowUs`.
RefreshStage StageAt(const SimDisplay::Refresh& refresh, std::uint64_t nowUs) noexcept;

// Returns the window's title while `refresh` is at `stage`. The title names the
// refresh until it is over.
const char* TitleFor(RefreshStage stage, const SimDisplay::Refresh& refresh, bool asleep) noexcept;

// The picture in the window: what the panel shows at one moment, turned for the
// window, at 32 bits per pixel.
class PanelView {
 public:
  // A white pixel and a black pixel, as opaque 0xAARRGGBB.
  static constexpr std::uint32_t kWhite = 0xFFFFFFFF;
  static constexpr std::uint32_t kBlack = 0xFF000000;

  // Constructs a view of a panel of size `panel`, in the panel's own
  // orientation. `reading` is the turn into reading orientation.
  PanelView(core::DisplaySize panel, ReadingTurn reading, ViewTurn turn = ViewTurn::kAsRead);

  // Returns the picture's width and height.
  core::DisplaySize Size() const noexcept;
  ViewTurn Turn() const noexcept { return turn_; }
  // Takes effect at the next Update().
  void SetTurn(ViewTurn turn) noexcept { turn_ = turn; }

  // Returns whether the picture includes the ghosts that `display` computes
  // (SimDisplay::KeepGhosts()). By default, it does. SetGhosts() takes effect
  // at the next Update().
  bool Ghosts() const noexcept { return ghosts_; }
  void SetGhosts(bool shown) noexcept { ghosts_ = shown; }

  // Updates the picture to what `display` looks like at `nowUs`. Returns
  // whether it painted the picture again, because the panel, the turn, or the
  // choice of ghosts changed.
  bool Update(const SimDisplay& display, std::uint64_t nowUs);

  // Returns the rows of the picture, top to bottom. Each pixel is kWhite,
  // kBlack, or a gray between them. The gray is one of the panel's levels, or a
  // level that a ghost darkens.
  std::span<const std::uint32_t> Pixels() const noexcept { return pixels_; }
  // Returns the stage of the last refresh in the picture.
  RefreshStage Stage() const noexcept { return stage_; }

 private:
  // Paints the panel's levels, one byte per pixel (SimDisplay::ShownLevels()).
  // Darkens each by its ghost, unless `ghosts` is empty.
  void Paint(std::span<const std::uint8_t> shownLevels, std::uint32_t levels, std::span<const std::uint16_t> ghosts);
  // Paints the levels with black and white swapped, without ghosts.
  void PaintInverted(std::span<const std::uint8_t> shownLevels, std::uint32_t levels);
  // Returns the index in the picture of the pixel in column `x` of the panel's
  // row `y`.
  std::size_t PlaceOf(std::size_t x, std::size_t y) const noexcept;
  void Fill(std::uint32_t pixel);

  // Returns the number of quarter-turns clockwise from the panel's own
  // orientation to the window's.
  unsigned QuarterTurns() const noexcept;

  core::DisplaySize panel_;
  ReadingTurn reading_;
  ViewTurn turn_;
  bool ghosts_ = true;
  std::vector<std::uint32_t> pixels_;
  // The state from which Update() last painted the picture, so that it can
  // detect a change. `painted_` is false until the first painting.
  bool painted_ = false;
  int refreshCount_ = 0;
  RefreshStage stage_ = RefreshStage::kAfter;
  ViewTurn paintedTurn_ = ViewTurn::kAsRead;
  bool paintedGhosts_ = true;
};

}  // namespace bn::hw
