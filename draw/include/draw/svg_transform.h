#pragma once

#include <string_view>

#include "draw/fixed.h"

namespace bn::draw {

// Parses the value of an SVG `transform`: a list of `matrix(...)`,
// `translate(...)`, `scale(...)`, `rotate(...)`, `skewX(...)`, and
// `skewY(...)`, with white space or commas as separators. Sets `matrix` to
// their product, which applies the last item of the list first. An empty list
// and "none" in any case give the identity.
//
// Returns false, and does not change `matrix`, if the text is not valid. Sets
// `clamped` if a number or the product was too large, and was clamped.
[[nodiscard]] bool ParseSvgTransform(std::string_view text, Matrix& matrix, bool& clamped) noexcept;

}  // namespace bn::draw
