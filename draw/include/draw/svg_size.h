#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

#include "draw/fixed.h"
#include "draw/svg_tags.h"
#include "draw/svg_values.h"

namespace bn::draw {

// The size that a file's first `svg` specifies.
struct SvgSize {
  bool known = false;  // That element's attributes have been read.
  bool hasWidth = false;
  bool hasHeight = false;
  bool hasBox = false;
  SvgLength width;
  SvgLength height;
  SvgBox box;

  // Computes the drawing's size in pixels from its `width` and `height`, and
  // treats a percentage as missing. Computes a missing side from the other side
  // and the view box's aspect ratio. If both are missing, uses the view box's
  // size. Without a view box of positive size, a missing width is 300 and a
  // missing height is 150, as in a browser. Sets both sides to zero if the
  // drawing specifies a side of zero or less; otherwise, both are positive.
  void Natural(Fixed& naturalWidth, Fixed& naturalHeight) const noexcept;
};

// Reads the size of a drawing from the first tag of its file: the `width`, the
// `height` and the `viewBox` of the first element, which must be `svg`, with or
// without the prefix "svg:".
//
// The caller reads the file with an SvgTagReader and passes each item that the
// tag reader reports to Take(). SvgRenderer and PictureSizes both read a
// drawing's size this way, so the size that the importer records for a drawing
// is the size that the renderer fits. The class needs nothing of the renderer,
// so code that reads only sizes does not link the code that draws.
//
// An attribute whose value is not valid, or is longer than kLongestValue,
// leaves the size as it was. Where a tag has an attribute twice, which XML does
// not allow, the last valid value counts.
//
// Take() does work in proportion to the item's text, and parses at most one
// value. The object is 256 bytes on the device. Used by one task.
class SvgSizeReader {
 public:
  static constexpr std::size_t kLongestValue = 192;

  // Whether `attribute` is one of the three that this class reads.
  static bool Reads(std::string_view attribute) noexcept { return PartOf(attribute) != Part::kNone; }

  // Takes the next item of the file. Does nothing once the size is known, or
  // once the first element has turned out not to be `svg`.
  void Take(const SvgTagToken& token) noexcept;

  // The size, which is `known` once the first tag has ended.
  const SvgSize& Size() const noexcept { return size_; }
  // The file's first element is not `svg`, so the file is not a drawing.
  bool NotSvg() const noexcept { return notSvg_; }
  // Whether one of the three attributes had a value that is not valid, and
  // whether the view box had a number too large, clamped to the largest that
  // fits.
  bool BadValue() const noexcept { return badValue_; }
  bool Clamped() const noexcept { return clamped_; }

 private:
  enum class Part : std::uint8_t { kNone, kWidth, kHeight, kBox };
  static Part PartOf(std::string_view attribute) noexcept;

  // Parses the value of the attribute that has ended, if it is one of the three.
  void EndAttribute() noexcept;

  SvgSize size_;
  bool notSvg_ = false;
  bool badValue_ = false;
  bool clamped_ = false;
  Part part_ = Part::kNone;  // Which attribute is being read.
  bool tooLong_ = false;
  std::uint8_t valueSize_ = 0;
  static_assert(kLongestValue <= 255);
  std::array<char, kLongestValue> value_{};
};

}  // namespace bn::draw
