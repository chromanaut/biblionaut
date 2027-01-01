#pragma once

#include <cstddef>
#include <span>
#include <string_view>

#include "css_sink.h"

// Parses the selectors of a rule, for CssReader (epub/css.h). Only this part's own
// sources use this header. docs/css.md (Selectors) lists the supported selectors.

namespace bn::epub::css {

// Returns the end of the first selector in a list: a comma outside brackets and
// quotes, or the end of the text.
std::size_t SelectorEnd(std::span<const char> text) noexcept;

// Reads one selector, and reports it to the sink. If the selector is invalid or
// unsupported, reports it as dropped instead, and returns false.
bool ReadSelector(const Sink& sink, std::span<char> text) noexcept;

// Reads the name at `at`, decodes its escapes in place, and moves `at` past it.
// Returns an empty view if no name begins there.
std::string_view TakeName(std::span<char> text, std::size_t& at) noexcept;

// Converts the ASCII letters of `text` to lowercase.
void LowerInPlace(std::span<char> text) noexcept;

}  // namespace bn::epub::css
