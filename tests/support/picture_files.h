#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <vector>

#include "draw/picture_cache.h"

namespace bn::test {

// A picture in a file of the picture cache (draw/picture_cache.h).
// StoredPictures() finds it even if no list in the file points to it.
struct StoredPicture {
  std::size_t at = 0;        // The offset of its header.
  std::size_t rowsAt = 0;    // The offset of its rows.
  std::size_t rowBytes = 0;  // The bytes in a row.
  std::uint16_t width = 0;   // Its size, in pixels.
  std::uint16_t height = 0;
  std::uint16_t levels = 0;  // The panel's levels.

  std::size_t RowsEnd() const { return rowsAt + (rowBytes * height); }
};

// Returns the pictures in `file`, in order.
inline std::vector<StoredPicture> StoredPictures(const std::vector<std::uint8_t>& file) {
  constexpr std::size_t kSector = draw::PictureCache::kSectorBytes;
  constexpr std::string_view kMagic = "BNPC";
  const auto number = [&file](std::size_t at) {
    return static_cast<std::uint16_t>(file[at] | (std::uint32_t{file[at + 1]} << 8U));
  };
  std::vector<StoredPicture> pictures;
  for (std::size_t at = 0; at + kSector <= file.size();) {
    if (!std::equal(kMagic.begin(), kMagic.end(), file.begin() + static_cast<std::ptrdiff_t>(at))) {
      at += kSector;
      continue;
    }
    StoredPicture picture{.at = at,
                          .rowsAt = at + draw::PictureCache::kHeaderBytes,
                          .width = number(at + 8),
                          .height = number(at + 10),
                          .levels = number(at + 6)};
    picture.rowBytes =
        draw::PictureCache::RowBytesFor({.width = picture.width, .height = picture.height, .levels = picture.levels});
    at = std::max(at + kSector, ((picture.RowsEnd() + kSector - 1) / kSector) * kSector);
    pictures.push_back(picture);
  }
  return pictures;
}

}  // namespace bn::test
