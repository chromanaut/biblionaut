#include "draw/svg_size.h"

#include <algorithm>
#include <cstdint>
#include <string_view>

#include "draw/fixed.h"
#include "draw/svg_tags.h"
#include "draw/svg_values.h"

namespace bn::draw {

void SvgSize::Natural(Fixed& naturalWidth, Fixed& naturalHeight) const noexcept {
  constexpr Fixed kUsualWidth = 300 * kFixedOne;
  constexpr Fixed kUsualHeight = 150 * kFixedOne;
  // The least value of a side computed from the view box. A very flat or narrow
  // box can produce a side that rounds to zero, which callers treat as no size.
  constexpr Fixed kLeastSide = 1;
  bool clamped = false;
  const bool wide = hasWidth && width.unit != SvgUnit::kPercent;
  const bool high = hasHeight && height.unit != SvgUnit::kPercent;
  const bool boxed = hasBox && box.width > 0 && box.height > 0;
  Fixed across = wide ? LengthIn(width, 0, clamped) : 0;
  Fixed down = high ? LengthIn(height, 0, clamped) : 0;
  if ((wide && across <= 0) || (high && down <= 0)) {
    naturalWidth = 0;
    naturalHeight = 0;
    return;
  }
  if (!wide && !high) {
    across = boxed ? box.width : kUsualWidth;
    down = boxed ? box.height : kUsualHeight;
  } else if (!wide) {
    across =
        boxed ? std::max(Clamp32((std::int64_t{down} * box.width) / box.height, clamped), kLeastSide) : kUsualWidth;
  } else if (!high) {
    down =
        boxed ? std::max(Clamp32((std::int64_t{across} * box.height) / box.width, clamped), kLeastSide) : kUsualHeight;
  }
  naturalWidth = across;
  naturalHeight = down;
}

SvgSizeReader::Part SvgSizeReader::PartOf(std::string_view attribute) noexcept {
  if (attribute == "width") {
    return Part::kWidth;
  }
  if (attribute == "height") {
    return Part::kHeight;
  }
  return attribute == "viewBox" ? Part::kBox : Part::kNone;
}

void SvgSizeReader::Take(const SvgTagToken& token) noexcept {
  if (size_.known || notSvg_) {
    return;
  }
  switch (token.kind) {
    case SvgTagToken::Kind::kOpen:
      // Take() returns early after the first tag ends, and an element cannot
      // begin inside a tag, so this is the first element.
      notSvg_ = token.text != "svg" && token.text != "svg:svg";
      break;
    case SvgTagToken::Kind::kAttribute:
      EndAttribute();
      part_ = PartOf(token.text);
      break;
    case SvgTagToken::Kind::kValue:
      if (part_ == Part::kNone) {
        break;
      }
      // EndAttribute() rejects a value that does not fit whole.
      if (token.text.size() > value_.size() - valueSize_) {
        tooLong_ = true;
      } else {
        std::ranges::copy(token.text, value_.begin() + valueSize_);
        valueSize_ = static_cast<std::uint8_t>(valueSize_ + token.text.size());
      }
      break;
    case SvgTagToken::Kind::kOpened:
      EndAttribute();
      size_.known = true;
      break;
    case SvgTagToken::Kind::kNone:
    case SvgTagToken::Kind::kClose:
    case SvgTagToken::Kind::kText:
      break;
  }
}

void SvgSizeReader::EndAttribute() noexcept {
  const std::string_view value(value_.data(), valueSize_);
  bool valid = false;
  switch (part_) {
    case Part::kNone:
      return;
    case Part::kWidth:
    case Part::kHeight: {
      SvgLength& side = part_ == Part::kWidth ? size_.width : size_.height;
      bool& has = part_ == Part::kWidth ? size_.hasWidth : size_.hasHeight;
      bool clamped = false;
      valid = !tooLong_ && ParseSvgLength(value, side, clamped);
      has = has || valid;
      break;
    }
    case Part::kBox:
      valid = !tooLong_ && ParseSvgViewBox(value, size_.box, clamped_);
      size_.hasBox = size_.hasBox || valid;
      break;
  }
  badValue_ = badValue_ || !valid;
  part_ = Part::kNone;
  tooLong_ = false;
  valueSize_ = 0;
}

}  // namespace bn::draw
