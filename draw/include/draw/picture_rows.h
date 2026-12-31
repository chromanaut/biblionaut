#pragma once

#include <cstddef>
#include <cstdint>
#include <span>

// How the pictures of a page reach the code that makes the page's strips for
// the panel: that code requests each picture's rows as it needs them.

namespace bn::draw {

// The most pictures of a page that are placed as boxes.
inline constexpr std::size_t kMostPagePictures = 8;
// How many of its rows a page is made at a time. Where pictures stand side by
// side, each is requested this many rows at a time in turn.
inline constexpr std::size_t kPageBandRows = 16;

// Supplies the rows of the pictures on a page.
class PictureRows {
 public:
  // Writes row `y` of picture `index`, as it was placed on the page, counted
  // from the picture's top, into `ink`, which is as wide as the picture: a byte
  // per pixel, its ink from 0 (paper) to 3 (black). False if the row is not
  // available, and then the row stays paper.
  [[nodiscard]] virtual bool Row(std::uint32_t index, std::uint32_t y, std::span<std::uint8_t> ink) noexcept = 0;

 protected:
  ~PictureRows() = default;  // Never destroyed through the interface.
};

}  // namespace bn::draw
