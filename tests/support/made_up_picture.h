#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <span>
#include <utility>
#include <vector>

#include "core/display.h"
#include "panel_pixels.h"

// The pictures that the tests of the panel classes (hw/plane_panel.h,
// hw/level_panel.h) show.

namespace bn::test {

// The panel that the pictures fill.
inline constexpr core::DisplaySize kMadeUpPanel{.width = 64, .height = 40};

// A picture of `size` pixels in `levels` levels. `level(x, y)` returns the level
// of each pixel. Each strip is `across` rows high, or, with `columns`, `across`
// columns wide.
class MadeUpPicture final : public core::PanelPicture {
 public:
  using Level = std::function<std::uint32_t(std::size_t, std::size_t)>;

  MadeUpPicture(std::uint32_t levels, Level level, std::uint16_t across = 16, bool columns = false,
                core::DisplaySize size = kMadeUpPanel)
      : levels_(levels), level_(std::move(level)), across_(across), columns_(columns), size_(size) {}

  std::uint32_t Levels() const noexcept override { return levels_; }
  std::size_t StripCount() const noexcept override {
    const std::size_t extent = columns_ ? size_.width : size_.height;
    return (extent + across_ - 1) / across_;
  }
  core::PanelRect StripRect(std::size_t index) const noexcept override {
    const auto first = static_cast<std::uint16_t>(index * across_);
    if (columns_) {
      return {.firstRow = 0,
              .rows = size_.height,
              .firstColumn = first,
              .columns = static_cast<std::uint16_t>(std::min<std::size_t>(across_, size_.width - first))};
    }
    return {.firstRow = first,
            .rows = static_cast<std::uint16_t>(std::min<std::size_t>(across_, size_.height - first)),
            .firstColumn = 0,
            .columns = size_.width};
  }
  bool StripReady(std::size_t index) const noexcept override { return index < ready; }
  std::span<const std::uint8_t> Strip(std::size_t index) noexcept override {
    ++asked;
    order.push_back(index);
    if (index == failAt) {
      return {};
    }
    const core::PanelRect rect = StripRect(index);
    const std::size_t rowBytes = core::PixelRowBytes(rect.columns, levels_);
    const std::uint32_t bits = core::BitsPerPixel(levels_);
    pixels_.assign(rowBytes * rect.rows, 0);
    for (std::size_t r = 0; r < rect.rows; ++r) {
      for (std::size_t c = 0; c < rect.columns; ++c) {
        const std::uint32_t level = level_(rect.firstColumn + c, rect.firstRow + r);
        const std::size_t bit = c * bits;
        pixels_[(r * rowBytes) + (bit / 8)] |= static_cast<std::uint8_t>(level << (8 - bits - (bit % 8)));
      }
    }
    return pixels_;
  }
  core::StripBits WriteBits(std::size_t index, std::span<const core::PlaneStrip> planes) noexcept override {
    if (!writesBits) {
      return core::StripBits::kNotWritten;
    }
    ++bitsAsked;
    const core::PanelRect rect = StripRect(index);
    const std::size_t rowBytes = core::PixelRowBytes(rect.columns, 2);
    bool gray = false;
    for (const core::PlaneStrip& plane : planes) {
      std::ranges::fill(plane.bits, std::uint8_t{0});
      for (std::size_t r = 0; r < rect.rows; ++r) {
        for (std::size_t c = 0; c < rect.columns; ++c) {
          const std::uint32_t level = level_(rect.firstColumn + c, rect.firstRow + r);
          gray = gray || level == 1 || level == 2;
          if (InPlane(plane.rule, level)) {
            plane.bits[(r * rowBytes) + (c / 8)] |= static_cast<std::uint8_t>(0x80U >> (c % 8));
          }
        }
      }
    }
    return gray ? core::StripBits::kGrays : core::StripBits::kNoGrays;
  }
  void RefreshStarted() noexcept override { ++refreshes; }
  void OnThePanel() noexcept override { ++shown; }

  // Set this for a picture of four levels that also writes the planes' bits.
  bool writesBits = false;
  int bitsAsked = 0;               // Strips written as bits.
  int asked = 0;                   // Strips requested.
  std::vector<std::size_t> order;  // The index of each strip requested, in order.
  int refreshes = 0;               // Refreshes started.
  int shown = 0;                   // Calls to OnThePanel().
  std::size_t failAt = std::numeric_limits<std::size_t>::max();
  std::size_t ready = std::numeric_limits<std::size_t>::max();  // Strips below this are ready.

 private:
  std::uint32_t levels_;
  Level level_;
  std::uint16_t across_;
  bool columns_;
  core::DisplaySize size_;
  std::vector<std::uint8_t> pixels_;
};

// Squares() draws squares in two levels. Bands() draws each of four levels in a
// band of 16 columns.
inline std::uint32_t Squares(std::size_t x, std::size_t y) { return ((x / 8) + (y / 8)) % 2; }
inline std::uint32_t Bands(std::size_t x, std::size_t /*y*/) { return static_cast<std::uint32_t>(x / 16); }

}  // namespace bn::test
