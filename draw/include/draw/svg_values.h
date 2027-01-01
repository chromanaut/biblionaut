#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "draw/fixed.h"
#include "draw/svg_number.h"

// Parsers for the short values of SVG attributes: lengths, paints, opacities,
// view boxes, and how to fit a view box. Each function parses its whole text,
// and ignores white space around it. If the text is not valid, the function
// returns false. Except for ParseSvgLengths(), it then does not change the
// result.

namespace bn::draw {

// ---- Lengths ----

enum class SvgUnit : std::uint8_t {
  kNone,     // A number without a unit: units of the drawing.
  kPercent,  // Of the viewport's width, height, or size.
  kPx,
  kPt,  // A 72nd of an inch.
  kPc,  // Twelve points.
  kMm,
  kCm,
  kIn,  // 96 pixels.
  kEm,  // The font size. LengthIn() assumes 16 pixels.
  kEx,  // Half of the font size.
};

struct SvgLength {
  Number value = 0;
  SvgUnit unit = SvgUnit::kNone;
};

// Parses a length with any unit of SvgUnit: "12", "1.5px", "50%", "2em".
[[nodiscard]] bool ParseSvgLength(std::string_view text, SvgLength& length, bool& clamped) noexcept;

// Parses a list of lengths, separated by commas or white space, such as a
// `stroke-dasharray`: "5, 3", "2px 1 4%". Sets `count` to their number. Returns
// false for an empty list, and for a list with more lengths than `lengths` can
// hold. If it returns false, it may have changed `count` and `lengths`.
[[nodiscard]] bool ParseSvgLengths(std::string_view text, std::span<SvgLength> lengths, std::size_t& count,
                                   bool& clamped) noexcept;

// Returns a length in units of the drawing. A percentage is of `whole`.
Fixed LengthIn(const SvgLength& length, Fixed whole, bool& clamped) noexcept;

// ---- Paint ----

// A color becomes the gray that GrayOf() (draw/gray.h) computes for it.

// The paint of a shape's fill or stroke.
struct SvgPaint {
  enum class Kind : std::uint8_t {
    kNone,     // Nothing.
    kGray,     // A color, in `gray` and `alpha`.
    kCurrent,  // The value of `color`.
    kInherit,  // The paint of the parent element.
  };

  Kind kind = Kind::kGray;
  std::uint8_t gray = 0;
  std::uint8_t alpha = 255;
  // Whether the paint refers to a gradient or a pattern in the file
  // (`url(...)`). The other fields then hold the fallback that follows the
  // reference, or kNone if there is none.
  bool server = false;

  friend bool operator==(const SvgPaint&, const SvgPaint&) = default;
};

// Parses a color, in letters of either case. The color can be "#rgb" or
// "#rrggbb", with an optional further component for the opacity. It can be
// "rgb(...)" or "rgba(...)", with numbers or percentages. Or it can be
// "transparent", "rebeccapurple", or a color keyword of SVG 1.1.
// ParseSvgColour() does not support `hsl()` and CSS's other color functions, or
// the names of system colors.
[[nodiscard]] bool ParseSvgColour(std::string_view text, std::uint8_t& gray, std::uint8_t& alpha) noexcept;

// Parses a paint: a color, "none", "currentColor", "inherit", or "url(...)".
// After "url(...)", a color, "none", or "currentColor" may follow as the
// fallback.
[[nodiscard]] bool ParseSvgPaint(std::string_view text, SvgPaint& paint) noexcept;

// Parses an opacity, "0.5" or "50%", as a number from 0 to 255. Clamps a value
// outside the range.
[[nodiscard]] bool ParseSvgOpacity(std::string_view text, std::uint8_t& opacity) noexcept;

// ---- Boxes ----

struct SvgBox {
  Fixed x = 0;
  Fixed y = 0;
  Fixed width = 0;
  Fixed height = 0;

  friend bool operator==(const SvgBox&, const SvgBox&) = default;
};

// Parses a `viewBox`: four numbers, separated by white space or commas. The
// width and the height may be zero or negative, so the caller must check them.
[[nodiscard]] bool ParseSvgViewBox(std::string_view text, SvgBox& box, bool& clamped) noexcept;

// How to fit a view box into a space (`preserveAspectRatio`).
struct SvgFit {
  enum class Align : std::uint8_t { kMin, kMid, kMax };

  // The alignment of the box on each axis, if it does not fill the space.
  Align x = Align::kMid;
  Align y = Align::kMid;
  // Whether to stretch the box to fill the space, and ignore its aspect ratio
  // ("none").
  bool stretch = false;
  // Whether to scale the box until it covers the space, so that part of the box
  // can be outside ("slice"). Otherwise FitBox() scales the box until it just
  // fits inside ("meet").
  bool slice = false;

  friend bool operator==(const SvgFit&, const SvgFit&) = default;
};

// Parses "none", or "xMidYMid" and the eight values like it, optionally
// followed by "meet" or "slice".
[[nodiscard]] bool ParseSvgFit(std::string_view text, SvgFit& fit) noexcept;

// Returns the matrix that places `box` in `space` as `fit` specifies. Both must
// have a width and a height greater than zero.
Matrix FitBox(const SvgBox& box, const SvgBox& space, const SvgFit& fit, bool& clamped) noexcept;

}  // namespace bn::draw
