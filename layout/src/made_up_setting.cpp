#include "layout/made_up_setting.h"

#include <algorithm>
#include <string_view>
#include <utility>

#include "layout/made_up_face.h"
#include "layout/picture_shape.h"

namespace bn::layout {

namespace {

using epub::BlockStyle;
using epub::SegmentBlock;
using epub::StyleLength;

// The reader's text size, in pixels; the height of a line where a block does
// not specify one, in thousandths of its text size; and the height of a picture
// whose size nothing specifies.
constexpr std::int64_t kTextSize = 16;
constexpr std::int64_t kUsualLineHeight = 1250;
constexpr std::int64_t kUnknownPicture = 100;
// The gap between a drop cap and the lines beside it, in quarters of a pixel.
constexpr std::uint32_t kDroppedSpace = 16;

// A length in quarters of a pixel, on a page whose text is `pageWidth` wide.
// Its first amount is a proportion of the reader's text size, whatever the size
// of the block's own text: a length that a book wrote in em was converted to
// that when the block's record was written. Each of its three amounts is
// truncated to a whole number of quarters.
std::int64_t Quarters(const StyleLength& length, std::int64_t pageWidth) noexcept {
  return ((length.em * kTextSize * 4) / 64) + (length.px / 2) + ((length.percent * pageWidth) / 6400);
}

std::int64_t Pixels(const StyleLength& length, std::int64_t pageWidth) noexcept {
  return Quarters(length, pageWidth) / 4;
}

std::uint16_t Held(std::int64_t value, std::int64_t least, std::int64_t most) noexcept {
  return static_cast<std::uint16_t>(std::clamp<std::int64_t>(value, least, most));
}

}  // namespace

void MadeUpSetting::MeasureBlock(const SegmentBlock& block, BlockMeasures& measures) noexcept {
  const BlockStyle& said = block.style;
  const std::int64_t size = said.size;
  const std::int64_t pageWidth = geometry_.width;
  const std::int64_t narrowest = pageWidth / 10;
  SideMargins margins{.left = Quarters(said.marginLeft, pageWidth), .right = Quarters(said.marginRight, pageWidth)};
  if (IsCentered(said)) {
    margins = CenteredMargins(margins.left, margins.right, Quarters(said.width, pageWidth), pageWidth);
  }
  const BlockSides sides =
      HeldSides(margins.left, margins.right, Quarters(said.indent, pageWidth), said.direction != 0, pageWidth, limits_);
  measures.restWidth = Held(pageWidth - sides.left - sides.right, 0, pageWidth);
  measures.firstWidth = Held(pageWidth - sides.firstLeft - sides.firstRight, 0, pageWidth);
  measures.left = Held(sides.left, 0, pageWidth);
  // Half the reader's text size between a table's columns, and no column
  // narrower than a tenth of the page.
  measures.columnGap = static_cast<std::uint16_t>(kTextSize * 2);
  measures.narrowestColumn = static_cast<std::uint16_t>(narrowest);
  measures.pageWidth = static_cast<std::uint16_t>(pageWidth);
  // A character of a block in a cell counts as wide as the average width of the
  // letters most used in English, in the made-up face.
  if ((said.has & epub::kBlockTable) != 0) {
    constexpr std::string_view kLetters = "etaoinshrdlu";
    std::uint32_t widths = 0;
    for (const char letter : kLetters) {
      widths += MadeUpFace::CharacterWidth(letter, 0);
    }
    measures.characterWidth = static_cast<std::uint16_t>((widths + (kLetters.size() / 2)) / kLetters.size());
  }
  // A number of thousandths of the block's text size, truncated.
  const auto ofSize = [size](std::int64_t thousandths) { return (kTextSize * size * thousandths) / 1000000; };
  std::int64_t lineHeight = ofSize(kUsualLineHeight);
  if (SaysLineHeight(said)) {
    lineHeight = HeldLineHeight(said.lineMultiple != 0 ? ofSize(said.lineMultiple) : Pixels(said.lineHeight, pageWidth),
                                limits_, ofSize);
  }
  measures.lineHeight = Held(lineHeight, 1, 65535);
  measures.spaceBefore =
      static_cast<std::uint16_t>(HeldSpace(Pixels(said.spaceBefore, pageWidth), geometry_.height, limits_));
  measures.spaceAfter =
      static_cast<std::uint16_t>(HeldSpace(Pixels(said.spaceAfter, pageWidth), geometry_.height, limits_));
  measures.hyphenPenalty = 0;
}

void MadeUpSetting::MeasureRun(const SegmentBlock& block, const epub::RunStyle& run, RunMeasures& measures) noexcept {
  measures.style = static_cast<std::uint16_t>(((run.bits & epub::kTextBold) != 0 ? 1U : 0U) |
                                              ((run.bits & epub::kTextItalic) != 0 ? 2U : 0U));
  // A heading's words are not broken, and a run's are broken by its
  // language's hyphenator.
  const bool heading = block.kind == std::to_underlying(epub::SegmentBlockKind::kHeading);
  measures.hyphenator = heading ? nullptr : hyphenators_.For(run.language);
}

void MadeUpSetting::MeasureDropped(const SegmentBlock& block, const epub::RunStyle& run, std::string_view capital,
                                   DroppedMeasures& measures) noexcept {
  measures = DroppedMeasures{};
  const std::uint32_t lines = DroppedLines(run.size);
  if (lines == 0) {
    return;
  }
  RunMeasures in;
  MeasureRun(block, run, in);
  std::uint32_t width = 0;
  for (const char byte : capital) {
    width += MadeUpFace::CharacterWidth(byte, in.style);
  }
  width = (width * lines) + kDroppedSpace;
  BlockMeasures of;
  MeasureBlock(block, of);
  const std::uint32_t narrowest = geometry_.width / 10U;
  if (std::uint32_t{of.restWidth} < narrowest + width) {
    return;
  }
  measures.lines = static_cast<std::uint8_t>(lines);
  measures.width = static_cast<std::uint16_t>(width);
}

void MadeUpSetting::MeasureDroppedPicture(const SegmentBlock& block, const StyleLength& width,
                                          const StyleLength& height, const epub::SegmentPicture* picture,
                                          DroppedMeasures& measures) noexcept {
  measures = DroppedMeasures{};
  const std::uint32_t lines = DroppedPictureLines(BookPictureSize(width, height, picture));
  const PictureShape shape = PictureShape::Of(picture);
  if (lines == 0 || !shape.Known()) {
    return;
  }
  BlockMeasures of;
  MeasureBlock(block, of);
  // As high as the lines it stands beside, and as wide as that makes it, in
  // quarters of a pixel, truncated.
  const std::uint64_t across = (std::uint64_t{shape.across} * lines * of.lineHeight * 4U) / shape.down;
  const std::uint64_t taken = across + kDroppedSpace;
  const std::uint32_t narrowest = geometry_.width / 10U;
  if (std::uint64_t{of.restWidth} < narrowest + taken) {
    return;
  }
  measures.lines = static_cast<std::uint8_t>(lines);
  measures.width = static_cast<std::uint16_t>(taken);
}

std::uint16_t MadeUpSetting::PictureHeight(const SegmentBlock& /*block*/, const StyleLength& /*width*/,
                                           const StyleLength& height, const epub::SegmentPicture* picture) noexcept {
  // As high as the picture, scaled to fit the page's width; or its declared
  // height; or the height of a picture whose size nothing specifies.
  const std::int64_t pageWidth = geometry_.width;
  std::int64_t lineHeight = Pixels(height, pageWidth);
  lineHeight = lineHeight > 0 ? lineHeight : kUnknownPicture;
  if (const PictureShape shape = PictureShape::Of(picture); shape.Known()) {
    const std::int64_t widthInPixels = pageWidth / 4;
    lineHeight = shape.across > widthInPixels ? (std::int64_t{shape.down} * widthInPixels) / shape.across
                                              : std::int64_t{shape.down};
  }
  return Held(std::min<std::int64_t>(lineHeight, geometry_.height), 1, 65535);
}

}  // namespace bn::layout
