#include "draw/picture_size.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "core/byte_source.h"
#include "core/picture_size.h"
#include "core/text.h"
#include "draw/fixed.h"
#include "draw/jpeg.h"
#include "draw/png.h"
#include "draw/svg_size.h"
#include "draw/svg_tags.h"

namespace bn::draw {

namespace {

// A side of a drawing in pixels, from its fixed-point size: rounded to the
// nearest pixel, with a minimum of one; 0 for a size of zero or less.
std::uint32_t Pixels(Fixed side) noexcept {
  if (side <= 0) {
    return 0;
  }
  return std::max<std::uint32_t>(1, (static_cast<std::uint32_t>(side) + (kFixedOne / 2)) / kFixedOne);
}

}  // namespace

PictureSizes::PictureSizes() noexcept : png_({}, {}), jpeg_({}) {}

void PictureSizes::Begin(core::ByteSource& source, core::PictureKind kind) noexcept {
  source_ = &source;
  kind_ = kind;
  more_ = true;
  fill_ = 0;
  at_ = 0;
  ended_ = false;
  switch (kind) {
    case core::PictureKind::kPng:
      png_.Begin(source, nullptr);
      break;
    case core::PictureKind::kJpeg:
      jpeg_.Begin(source, nullptr);
      break;
    case core::PictureKind::kSvg:
      svgTags_ = SvgTagReader();
      svgSize_ = SvgSizeReader();
      break;
    case core::PictureKind::kGif:
      break;
    case core::PictureKind::kOther:
      static_cast<void>(Done(0, 0));  // A kind that PictureSizes does not read: no size, and nothing to read.
      break;
  }
}

bool PictureSizes::Done(std::uint32_t width, std::uint32_t height) noexcept {
  more_ = false;
  const bool sized = width != 0 && height != 0;
  width_ = sized ? width : 0;
  height_ = height;  // Unused where the width is 0.
  return false;
}

bool PictureSizes::Step() noexcept {
  if (!more_) {
    return false;
  }
  switch (kind_) {
    case core::PictureKind::kPng:
      if (png_.Step()) {
        return true;
      }
      return png_.HeaderKnown() ? Done(png_.Header().width, png_.Header().height) : Done(0, 0);
    case core::PictureKind::kJpeg:
      if (jpeg_.Step()) {
        return true;
      }
      // The JPEG reader has read and checked the header, whether or not it
      // can decode the picture.
      return jpeg_.HeaderKnown() ? Done(jpeg_.Header().width, jpeg_.Header().height) : Done(0, 0);
    case core::PictureKind::kGif:
      return StepGif();
    case core::PictureKind::kSvg:
      return StepSvg();
    case core::PictureKind::kOther:
      break;
  }
  return Done(0, 0);
}

bool PictureSizes::StepGif() noexcept {
  // The signature and the logical screen's width and height, low byte
  // first, are all in the first kGifBytes. The sizer reads them over one or
  // more steps, until they are all in memory or the file ends.
  const std::ptrdiff_t read = source_->Read(std::span<std::uint8_t>(bytes_).subspan(fill_, kGifBytes - fill_));
  if (read <= 0) {
    return Done(0, 0);
  }
  fill_ += static_cast<std::size_t>(read);
  if (fill_ < kGifBytes) {
    return true;
  }
  constexpr std::string_view kOld = "GIF87a";
  constexpr std::string_view kNew = "GIF89a";
  const bool gif =
      std::equal(kOld.begin(), kOld.end(), bytes_.begin()) || std::equal(kNew.begin(), kNew.end(), bytes_.begin());
  if (!gif) {
    return Done(0, 0);
  }
  return Done(bytes_[6] | (std::uint32_t{bytes_[7]} << 8U), bytes_[8] | (std::uint32_t{bytes_[9]} << 8U));
}

bool PictureSizes::StepSvg() noexcept {
  if (svgSize_.Size().known) {
    Fixed width = 0;
    Fixed height = 0;
    svgSize_.Size().Natural(width, height);
    return Done(Pixels(width), Pixels(height));
  }
  if (svgSize_.NotSvg() || svgTags_.Status() != SvgTagStatus::kOk) {
    return Done(0, 0);
  }
  if (at_ == fill_) {
    if (ended_) {
      return Done(0, 0);  // The file ended before its first tag ended.
    }
    const std::ptrdiff_t read = source_->Read(bytes_);
    if (read < 0) {
      return Done(0, 0);
    }
    fill_ = static_cast<std::size_t>(read);
    at_ = 0;
    ended_ = read == 0;
    return true;
  }
  const std::string_view text = core::TextOf(std::span(bytes_).subspan(at_, fill_ - at_));
  std::size_t taken = 0;
  for (std::uint32_t tokens = 0; tokens < kSvgTokensPerStep && taken < text.size(); ++tokens) {
    SvgTagToken token;
    taken += svgTags_.Next({text.data() + taken, text.size() - taken}, token);
    svgSize_.Take(token);
  }
  at_ += taken;
  return true;
}

bool PictureSizes::Size(std::uint32_t& width, std::uint32_t& height) const noexcept {
  // Done() sets both sides or neither.
  if (more_ || width_ == 0) {
    return false;
  }
  width = width_;
  height = height_;
  return true;
}

}  // namespace bn::draw
