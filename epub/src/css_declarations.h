#pragma once

#include <string_view>

#include "css_sink.h"

// Parses declarations, for CssReader and ReadCssDeclarations() (epub/css.h). Only
// this part's own sources use this header. docs/css.md (Properties) describes the
// supported values.

namespace bn::epub::css {

// Reports one declaration, "name: value", to the sink, or drops it.
void Declare(const Sink& sink, std::string_view text) noexcept;

// Removes the next piece of a value from `rest`, and returns it. Spaces separate
// the pieces, except inside parentheses and quotes.
std::string_view NextPiece(std::string_view& rest) noexcept;

}  // namespace bn::epub::css
