#pragma once

#include <cstddef>
#include <span>
#include <string_view>

#include "core/text.h"

// Helpers for the text of a style sheet. Only this part's own sources use them.

namespace bn::epub::css {

// Returns whether a byte can be in a name: a letter, a digit, `-`, `_`, or a
// byte of a non-ASCII character.
constexpr bool IsNameByte(char ch) noexcept {
  return core::IsAsciiLetter(ch) || core::IsAsciiDigit(ch) || ch == '-' || ch == '_' ||
         static_cast<unsigned char>(ch) >= 0x80U;
}

inline std::string_view ViewOf(std::span<const char> text) noexcept { return {text.data(), text.size()}; }

// Returns `text` without the white space at either end.
inline std::string_view Trimmed(std::string_view text) noexcept { return core::TrimAsciiSpace(text); }

inline std::span<char> Trimmed(std::span<char> text) noexcept {
  const std::string_view kept = core::TrimAsciiSpace(ViewOf(text));
  return text.subspan(static_cast<std::size_t>(kept.data() - text.data()), kept.size());
}

}  // namespace bn::epub::css
