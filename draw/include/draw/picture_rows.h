#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

namespace bn::draw {

// The most pictures that a page can have as boxes: areas whose rows come from
// PictureRows.
inline constexpr std::size_t kMostPagePictures = 8;
// The number of rows that the glyph panel makes at a time on a page with
// pictures. If two pictures are side by side, the panel requests up to this
// many rows of one picture, and then of the other.
inline constexpr std::size_t kPageBandRows = 16;

// Supplies the rows of the pictures on a page to the glyph panel
// (ui/glyph_panel.h), which requests them while it makes the page's strips.
class PictureRows {
 public:
  // Writes a row of picture `index` into `ink`, which is as wide as the picture
  // on the page: one byte per pixel, from 0 (paper) to 3 (black). `y` counts
  // from the picture's top. Returns false if the row is not available, and the
  // row then stays paper.
  [[nodiscard]] virtual bool Row(std::uint32_t index, std::uint32_t y, std::span<std::uint8_t> ink) noexcept = 0;

 protected:
  ~PictureRows() = default;  // Never destroyed through the interface.
};

}  // namespace bn::draw
