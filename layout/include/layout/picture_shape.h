#pragma once

#include <cstdint>

#include "epub/segment.h"

namespace bn::layout {

// A picture's own size in pixels, and the arithmetic that scales the picture
// and keeps its shape. The settings and the page drawer all use this struct, so
// that they compute the same size for the same picture.
struct PictureShape {
  std::uint32_t across = 0;
  std::uint32_t down = 0;

  // Returns the shape of a picture from the chapter's record of it. The shape
  // is not Known() if `picture` is null, if the importer could not read the
  // file's size, or if a side is 0.
  static constexpr PictureShape Of(const epub::SegmentPicture* picture) noexcept {
    if (picture == nullptr || !picture->sized || picture->width == 0 || picture->height == 0) {
      return {};
    }
    return {.across = picture->width, .down = picture->height};
  }

  // Call the functions below only if this returns true.
  constexpr bool Known() const noexcept { return across != 0 && down != 0; }

  // Return the other side of the picture at a height or a width, rounded to the
  // nearest pixel and at least 1.
  constexpr std::int64_t WidthAt(std::int64_t height) const noexcept {
    return AtLeastOne(((std::int64_t{across} * height) + (down / 2)) / down);
  }
  constexpr std::int64_t HeightAt(std::int64_t width) const noexcept {
    return AtLeastOne(((std::int64_t{down} * width) + (across / 2)) / across);
  }

  // Returns the height at which a document shows the picture. `width` and
  // `height` are the size that the document declares, in pixels, and a length
  // that is not positive declares nothing. If the document declares both, the
  // picture fits within both. If it declares neither, the result is the
  // picture's own height. The result is at least 1.
  constexpr std::int64_t HeightAsDeclared(std::int64_t width, std::int64_t height) const noexcept {
    if (width <= 0) {
      return height > 0 ? height : std::int64_t{down};
    }
    const std::int64_t fromWidth = HeightAt(width);
    return height > 0 && height < fromWidth ? height : fromWidth;
  }

 private:
  static constexpr std::int64_t AtLeastOne(std::int64_t length) noexcept { return length < 1 ? 1 : length; }
};

}  // namespace bn::layout
