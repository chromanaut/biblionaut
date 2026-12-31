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

// A picture at the start of a row, such as a book's cover: where its bitmap
// begins in the glyph panel's memory for bitmaps (GlyphPanel::UseBitmaps()),
// and its size. With no size, the row has an empty frame in its place, for a
// picture that is still being made; or, if it is `blank`, only the room for
// one, so that its text begins where that of the rows with a picture does.
struct RowPicture {
  std::uint32_t at = 0;
  RowPictureSize size = {};
  bool blank = false;

  bool operator==(const RowPicture&) const noexcept = default;
};

}  // namespace bn::ui
