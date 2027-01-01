#pragma once

#include <cstdint>

namespace bn::fonts {

// The version of the measurements and bitmaps that fonts/glyph.h produces. It
// is part of each key in the glyph store, which therefore never returns a glyph
// of another version. Raise it when you change what DrawGlyph() produces.
// kGlyphRules is for faces with a hint map (draw/face_plan.h), and
// kUniformRules is for faces that hint every glyph. The two must differ.
inline constexpr std::uint16_t kGlyphRules = 4;
inline constexpr std::uint16_t kUniformRules = 2;

}  // namespace bn::fonts
