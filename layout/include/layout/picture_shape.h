#pragma once

#include <cstdint>

#include "epub/segment.h"

namespace bn::layout {

// A picture's own size in pixels, and the arithmetic that keeps its shape. The
// pager's rules, the settings and the page drawer all scale a picture through
// this struct, so each of them computes the same size for the same picture.
struct PictureShape {
  std::uint32_t across = 0;
  std::uint32_t down = 0;

  // The shape of the picture that a chapter records. It is not known where
  // `picture` is null, where the importer could not read the size of the
  // picture's file, or where either side is 0.
  static constexpr PictureShape Of(const epub::SegmentPicture* picture) noexcept {
    if (picture == nullptr || !picture->sized || picture->width == 0 || picture->height == 0) {
      return {};
    }
    return {.across = picture->width, .down = picture->height};
  }

  // Whether the picture's own size is known. The functions below require it.
  constexpr bool Known() const noexcept { return across != 0 && down != 0; }

  // The width that keeps the picture's shape at `height`, and the height that
  // keeps it at `width`: rounded to the nearest pixel, and at least 1.
  constexpr std::int64_t WidthAt(std::int64_t height) const noexcept {
    return AtLeastOne(((std::int64_t{across} * height) + (down / 2)) / down);
  }
  constexpr std::int64_t HeightAt(std::int64_t width) const noexcept {
    return AtLeastOne(((std::int64_t{down} * width) + (across / 2)) / across);
  }

  // The height at which a document shows the picture, from the width and the
  // height that the document declares for it, in pixels; a length that is not
  // positive declares nothing. The picture is as high as its declared height,
  // or as its declared width makes it. Where the document declares both, it
  // keeps its shape and fits within both, and where the document declares
  // neither, it is as high as its own pixels. The result is at least 1.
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
