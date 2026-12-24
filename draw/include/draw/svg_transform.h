#pragma once

#include <string_view>

#include "draw/fixed.h"

namespace bn::draw {

// Parses the value of an SVG `transform`: a list of `matrix(...)`,
// `translate(...)`, `scale(...)`, `rotate(...)`, `skewX(...)` and
// `skewY(...)`, with spaces or a comma between them and between their
// numbers. It sets `matrix` to the product of them all, which applies the
// first after the second, after the third, and so on: the last in the list is
// the first applied to a point.
//
// Returns false if the text is not such a list, and leaves `matrix`
// unchanged: SVG does not draw an element at all if its transform cannot be
// parsed. An empty list is a valid list, and changes nothing. So does "none",
// in letters of either case, in place of the list.
//
// Sets `clamped` if a number was too large to hold, or the product of the
// matrices was, and the value was clamped to the largest that fits.
[[nodiscard]] bool ParseSvgTransform(std::string_view text, Matrix& matrix, bool& clamped) noexcept;

}  // namespace bn::draw
