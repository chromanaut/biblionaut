#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "draw/fixed.h"
#include "draw/gray.h"
#include "draw/svg_number.h"

// Parsers for the small values that an SVG file's attributes hold, other
// than path data and transforms: a length, a paint, an opacity, a view box,
// and how to fit a view box. Each parser reads the whole of its text, with any
// whitespace around it, and reports whether the text was a valid value.

namespace bn::draw {

// ---- Lengths ----

enum class SvgUnit : std::uint8_t {
  kNone,     // A bare number: units of the drawing.
  kPercent,  // Of the width, the height or the size of the viewport.
  kPx,
  kPt,  // A 72nd of an inch.
  kPc,  // Twelve points.
  kMm,
  kCm,
  kIn,  // 96 pixels.
  kEm,  // The font size, which is assumed to be 16 pixels,
  kEx,  // and half of it.
};

struct SvgLength {
  Number value = 0;
  SvgUnit unit = SvgUnit::kNone;
};

// Parses "12", "1.5px", "50%", "2em". Returns false if the text is not a
// number followed by nothing or by one of those units.
[[nodiscard]] bool ParseSvgLength(std::string_view text, SvgLength& length, bool& clamped) noexcept;

// Parses a list of lengths separated by commas or whitespace, as
// `stroke-dasharray` is written: "5, 3", "2px 1 4%". Sets `count` to the
// number of lengths. Returns false if any item is not a length, if there are
// more than `lengths` has room for, or if there are none.
[[nodiscard]] bool ParseSvgLengths(std::string_view text, std::span<SvgLength> lengths, std::size_t& count,
                                   bool& clamped) noexcept;

// Converts a length to units of the drawing, taking a percentage of `whole`.
Fixed LengthIn(const SvgLength& length, Fixed whole, bool& clamped) noexcept;

// ---- Paint ----

// The parsers convert a color to the gray that it looks like, with GrayOf()
// in draw/gray.h.

// What a shape is filled with.
struct SvgPaint {
  enum class Kind : std::uint8_t {
    kNone,     // Nothing.
    kGray,     // A color, as `gray`, with the opacity that `alpha` gives.
    kCurrent,  // The value of `color`.
    kInherit,  // The paint of the parent element.
  };

  Kind kind = Kind::kGray;
  std::uint8_t gray = 0;
  std::uint8_t alpha = 255;
  // The paint was written as a reference to a gradient or a pattern
  // defined elsewhere in the file. The other fields then hold the fallback
  // written after the reference, to use in its place, or kNone if there is no
  // fallback.
  bool server = false;

  friend bool operator==(const SvgPaint&, const SvgPaint&) = default;
};

// Parses a color: "#rgb" or "#rrggbb", either with a fourth component for
// the opacity; "rgb(...)" and "rgba(...)", in whole numbers or percentages;
// the names of CSS's seventeen basic colors, "grey", "cyan" and "magenta";
// and "transparent". Returns false if the text is none of those.
[[nodiscard]] bool ParseSvgColour(std::string_view text, std::uint8_t& gray, std::uint8_t& alpha) noexcept;

// Parses a paint: a color, "none", "currentColor", "inherit", or "url(...)",
// which may be followed by any of the first three. Returns false if the text
// is none of those.
[[nodiscard]] bool ParseSvgPaint(std::string_view text, SvgPaint& paint) noexcept;

// Parses an opacity, "0.5" or "50%", as a fraction of 255. A value below
// zero or above one is clamped to that range. Returns false if the text is
// not a number or a percentage.
[[nodiscard]] bool ParseSvgOpacity(std::string_view text, std::uint8_t& opacity) noexcept;

// ---- Boxes ----

struct SvgBox {
  Fixed x = 0;
  Fixed y = 0;
  Fixed width = 0;
  Fixed height = 0;

  friend bool operator==(const SvgBox&, const SvgBox&) = default;
};

// Parses a `viewBox`: four numbers, separated by whitespace or commas.
// Returns false if the text is not four numbers. A width or height of zero or
// less comes out as written: the caller that uses the box must check it.
[[nodiscard]] bool ParseSvgViewBox(std::string_view text, SvgBox& box, bool& clamped) noexcept;

// How to fit a view box into the space available for it, as
// `preserveAspectRatio` specifies.
struct SvgFit {
  enum class Align : std::uint8_t { kMin, kMid, kMax };

  // Where the box goes on each axis if it does not fill the space.
  Align x = Align::kMid;
  Align y = Align::kMid;
  // The box is stretched to fill the space in each direction, without keeping
  // its aspect ratio ("none").
  bool stretch = false;
  // The box is scaled up to cover the space, so that some of it lies outside
  // ("slice"), rather than down to lie inside it ("meet").
  bool slice = false;

  friend bool operator==(const SvgFit&, const SvgFit&) = default;
};

// Parses "none", or "xMidYMid" and the eight values like it, followed by
// "meet", "slice" or neither. Returns false if the text is not one of those.
[[nodiscard]] bool ParseSvgFit(std::string_view text, SvgFit& fit) noexcept;

// The matrix that places `box` within `space` as `fit` specifies. Both must
// have a width and a height greater than zero.
Matrix FitBox(const SvgBox& box, const SvgBox& space, const SvgFit& fit, bool& clamped) noexcept;

// `text` without the whitespace at either end.
std::string_view WithoutSpace(std::string_view text) noexcept;

// Whether `text` is `word`, in uppercase or lowercase. `word` is written in
// lowercase.
bool IsWord(std::string_view text, std::string_view word) noexcept;

}  // namespace bn::draw
