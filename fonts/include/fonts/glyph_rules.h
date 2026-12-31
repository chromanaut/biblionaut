#pragma once

#include <cstdint>

namespace bn::fonts {

// Glyph store keys use the font glyph number. Raise the version when
// DrawGlyph changes its measurements or pixels. The built-in reader
// uses a hint map. Standalone faces still align every glyph.
inline constexpr std::uint16_t kGlyphRules = 4;
inline constexpr std::uint16_t kUniformRules = 2;

}  // namespace bn::fonts
