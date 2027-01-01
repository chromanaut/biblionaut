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
  bool known = false;  // Whether SvgSizeReader has read all of that element's attributes.
  bool hasWidth = false;
  bool hasHeight = false;
  bool hasBox = false;
  SvgLength width;
  SvgLength height;
  SvgBox box;

  // Computes the drawing's size in pixels from its `width` and `height`. A
  // percentage counts as missing. A missing side comes from the other side and
  // the view box's aspect ratio, or, if both are missing, from the view box's
  // size. Without a view box of positive size, a missing width is 300 and a
  // missing height is 150, as in a browser. Sets both sides to zero if the
  // drawing specifies a side of zero or less. Otherwise, both are positive.
  void Natural(Fixed& naturalWidth, Fixed& naturalHeight) const noexcept;
};

// Reads a drawing's size from the `width`, `height`, and `viewBox` of its
// file's first element, which must be `svg` or `svg:svg`.
//
// The caller parses the file with an SvgTagReader, and passes each token to
// Take(). SvgRenderer and PictureSizes both use this class, so the size that
// the importer records for a drawing is the size that the renderer fits.
// docs/svg.md (Reading the tags) explains why this class is separate from the
// renderer.
//
// The class ignores a value that is not valid or is longer than kLongestValue.
// If a tag repeats an attribute, which XML does not allow, the last valid value
// applies.
//
// Take() does work in proportion to the token's text, and parses at most one
// value. Used by one task.
class SvgSizeReader {
 public:
  static constexpr std::size_t kLongestValue = 192;

  // Returns whether this class reads `attribute`.
  static bool Reads(std::string_view attribute) noexcept { return PartOf(attribute) != Part::kNone; }

  // Handles the file's next token. Does nothing after the size is known, or
  // after the first element was not `svg`.
  void Take(const SvgTagToken& token) noexcept;

  // Returns the size, which is `known` after the first tag ends.
  const SvgSize& Size() const noexcept { return size_; }
  // Returns whether the file's first element is not `svg`. Such a file is not a
  // drawing.
  bool NotSvg() const noexcept { return notSvg_; }
  // Returns whether the class ignored a value of one of the three attributes.
  bool BadValue() const noexcept { return badValue_; }
  // Returns whether the class clamped a number of the view box that was too
  // large.
  bool Clamped() const noexcept { return clamped_; }

 private:
  enum class Part : std::uint8_t { kNone, kWidth, kHeight, kBox };
  static Part PartOf(std::string_view attribute) noexcept;

  // Parses the value of the current attribute, if the class reads it.
  void EndAttribute() noexcept;

  SvgSize size_;
  bool notSvg_ = false;
  bool badValue_ = false;
  bool clamped_ = false;
  Part part_ = Part::kNone;  // The current attribute.
  bool tooLong_ = false;
  std::uint8_t valueSize_ = 0;
  static_assert(kLongestValue <= 255);
  std::array<char, kLongestValue> value_{};
};

}  // namespace bn::draw
