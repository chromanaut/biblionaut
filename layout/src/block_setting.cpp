#include "layout/block_setting.h"

#include <algorithm>
#include <cstdint>

#include "epub/segment.h"
#include "epub/style_values.h"
#include "layout/paragraph_setter.h"
#include "layout/picture_shape.h"
#include "layout/spacing_limits.h"

namespace bn::layout {

std::uint8_t DroppedLines(std::uint16_t size) noexcept {
  constexpr std::uint16_t kDroppedFrom = 1800;
  constexpr std::uint16_t kThreeAbove = 4000;
  return size < kDroppedFrom ? 0 : size <= kThreeAbove ? 2 : 3;
}

BookPicture BookPictureSize(const DeclaredPicture& picture) noexcept {
  const PictureShape shape = PictureShape::Of(picture.file);
  if (!shape.Known()) {
    return {};
  }
  // A length in CSS pixels, rounded to the nearest: an em is 64 parts, and a
  // pixel is 8. A length that is not positive declares nothing.
  const auto pixels = [](const epub::StyleLength& length) {
    const std::int64_t eighths = ((std::int64_t{length.em} * kBookTextPixels * 8) / 64) + length.px;
    return std::max<std::int64_t>((eighths + 4) / 8, 0);
  };
  const std::int64_t high = shape.HeightAsDeclared(pixels(picture.width), pixels(picture.height));
  return {.width = static_cast<std::uint32_t>(shape.WidthAt(high)), .height = static_cast<std::uint32_t>(high)};
}

std::uint8_t DroppedPictureLines(const BookPicture& shown) noexcept {
  if (shown.width == 0 || shown.width > kWidestDroppedPicture) {
    return 0;
  }
  // Its height as a letter's size is stated: in thousandths of the text's size.
  const std::uint64_t size = (std::uint64_t{shown.height} * 1000) / kBookTextPixels;
  return DroppedLines(static_cast<std::uint16_t>(std::min<std::uint64_t>(size, 65535)));
}

bool PictureStandsAlone(const BookPicture& shown) noexcept {
  if (shown.width == 0) {
    return false;
  }
  const std::uint64_t size = (std::uint64_t{shown.height} * 1000) / kBookTextPixels;
  return shown.width > kWidestDroppedPicture ||
         DroppedLines(static_cast<std::uint16_t>(std::min<std::uint64_t>(size, 65535))) != 0;
}

InlinePicture FitInline(const PictureShape& shape, std::int64_t height, std::int64_t lineHeight, std::int64_t baseline,
                        std::int64_t room, std::uint16_t units) noexcept {
  if (!shape.Known() || units == 0) {
    return {};
  }
  const std::int64_t line = std::clamp<std::int64_t>(lineHeight, 1, 65535);
  std::int64_t high = std::clamp<std::int64_t>(height, 1, line);
  std::int64_t wide = shape.WidthAt(high);
  const std::int64_t most = std::clamp<std::int64_t>(room, 1, kWidestPicture / units);
  if (wide > most) {
    wide = most;
    high = std::min(shape.HeightAt(wide), high);
  }
  const std::int64_t above = std::clamp<std::int64_t>(baseline, 0, line);
  return {.drawn = true,
          .style = PictureStyle(static_cast<std::uint16_t>(wide * units)),
          .width = static_cast<std::uint16_t>(wide),
          .height = static_cast<std::uint16_t>(high),
          .below = static_cast<std::uint16_t>(std::max<std::int64_t>(high - above, 0))};
}

std::uint8_t DroppedLines(const Capital& capital) noexcept {
  return capital.picture ? DroppedPictureLines(BookPictureSize(*capital.picture)) : DroppedLines(capital.run.size);
}

namespace {

// A limit's share of `whole`, in thousandths, rounded down to a whole unit;
// or `none` where the limit sets no limit.
std::int64_t ShareOf(std::uint16_t thousandths, std::int64_t whole, std::int64_t none) noexcept {
  return thousandths == kNoSpacingLimit ? none : (whole * thousandths) / 1000;
}

}  // namespace

bool IsCentered(const epub::BlockStyle& said) noexcept {
  return (said.breaking & epub::kBreakCentred) != 0 && (said.has & epub::kBlockWidth) != 0;
}

SideMargins CenteredMargins(std::int64_t left, std::int64_t right, std::int64_t width,
                            std::int64_t pageWidth) noexcept {
  const std::int64_t spare = pageWidth - left - right - width;
  if (spare <= 0) {
    return {.left = left, .right = right};
  }
  return {.left = left + (spare / 2), .right = right + spare - (spare / 2)};
}

BlockSides HeldSides(std::int64_t left, std::int64_t right, std::int64_t indent, bool fromRight, std::int64_t pageWidth,
                     const SpacingLimits& limits) noexcept {
  const std::int64_t page = std::max<std::int64_t>(pageWidth, 0);
  const std::int64_t room = page - (page / 10);  // The most of the page that the margins may occupy.
  const std::int64_t mostMargin = std::min(ShareOf(limits.mostMargin, page, page), room);
  const std::int64_t mostIndent = ShareOf(limits.mostIndent, page, page);
  BlockSides sides;
  sides.left = std::clamp<std::int64_t>(left, 0, mostMargin);
  sides.right = std::clamp<std::int64_t>(right, 0, std::min(mostMargin, room - sides.left));
  sides.firstLeft = sides.left;
  sides.firstRight = sides.right;
  std::int64_t& start = fromRight ? sides.firstRight : sides.firstLeft;
  const std::int64_t other = fromRight ? sides.left : sides.right;
  start = std::clamp<std::int64_t>(start + std::clamp<std::int64_t>(indent, -mostIndent, mostIndent), 0, room - other);
  return sides;
}

std::int64_t HeldSpace(std::int64_t space, std::int64_t pageHeight, const SpacingLimits& limits) noexcept {
  return std::clamp<std::int64_t>(
      space, 0, std::min<std::int64_t>(ShareOf(limits.mostSpace, std::max<std::int64_t>(pageHeight, 0), 65535), 65535));
}

bool SaysLineHeight(const epub::BlockStyle& said) noexcept {
  return (said.has & epub::kBlockLineHeight) != 0 && (said.lineMultiple != 0 || !said.lineHeight.IsZero());
}

}  // namespace bn::layout
