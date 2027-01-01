#pragma once

#include <cstdint>

namespace bn::ui {

// The size in pixels of a picture at the start of a row. Each side is at most
// 255, the glyph panel's limit for a bitmap (GlyphPanel::PlaceBitmap()).
struct RowPictureSize {
  std::uint8_t width = 0;
  std::uint8_t height = 0;

  bool Empty() const noexcept { return width == 0 || height == 0; }
  bool operator==(const RowPictureSize&) const noexcept = default;
};

// A picture at the start of a row, such as a book's cover. `at` is where its
// bitmap begins in the glyph panel's memory for bitmaps
// (GlyphPanel::UseBitmaps()). If `size` is empty, the picture is not ready, and
// the row shows an empty frame. If `blank` is true, the row shows no frame, and
// only leaves the space, so that its text lines up with the other rows.
struct RowPicture {
  std::uint32_t at = 0;
  RowPictureSize size = {};
  bool blank = false;

  bool operator==(const RowPicture&) const noexcept = default;
};

}  // namespace bn::ui
