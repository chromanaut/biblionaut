#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <string_view>

#include "fonts/shaped_line.h"

namespace bn::font_tool {

using FontBytes = std::span<const std::uint8_t>;

// A text, its font, and the glyphs that shaping it must produce.
struct ShapeSample {
  const char* name;
  std::string_view text;
  FontBytes file;
  std::span<const fonts::PositionedGlyph> expected;
  bool rtl;
  std::uint32_t expectedPixels;
  std::size_t begin = 0;
};

// The glyph numbers, byte clusters, origins, and advances at 30 px, in 64ths of
// a pixel, from hb-shape --utf8-clusters --no-glyph-names --font-size=1920. In
// the Hebrew line, the digits keep their left-to-right order.
inline constexpr fonts::PositionedGlyph kArabic[] = {
    {381, 16, 236, -376, 0}, {72, 16, 0, 0, 939},     {11, 14, 939, 0, 576},   {380, 10, 1619, -54, 0},
    {69, 10, 1515, 0, 595},  {380, 4, 2601, -288, 0}, {374, 4, 2605, -522, 0}, {34, 4, 2110, 0, 1273},
    {70, 2, 3383, 0, 407},   {8, 0, 3790, 0, 457}};
inline constexpr fonts::PositionedGlyph kIndic[] = {{551, 0, 0, 0, 497}, {90, 0, 497, 0, 1377}};
inline constexpr fonts::PositionedGlyph kHebrew[] = {
    {199, 19, 0, 0, 523},     {189, 17, 523, 0, 523}, {209, 15, 1046, 0, 1552}, {184, 13, 2598, 0, 1208},
    {208, 11, 3806, 0, 1136}, {3, 10, 4942, 0, 610},  {20, 7, 5552, 0, 1222},   {21, 8, 6774, 0, 1222},
    {22, 9, 7996, 0, 1222},   {3, 6, 9218, 0, 610},   {207, 4, 9828, 0, 1272},  {208, 2, 11100, 0, 1136},
    {204, 0, 12236, 0, 1160}};
inline constexpr fonts::PositionedGlyph kDigits[] = {
    {20, 7, 0, 0, 1222}, {21, 8, 1222, 0, 1222}, {22, 9, 2444, 0, 1222}};

inline auto Samples(FontBytes arabic, FontBytes indic, FontBytes hebrew) {
  return std::array{ShapeSample{"arabic", "السَّلَامُ", arabic, kArabic, true, 0xb9815f6f},
                    ShapeSample{"indic", "क्षि", indic, kIndic, false, 0x892ed2d7},
                    ShapeSample{"hebrew", "פרק 123 ראשון", hebrew, kHebrew, true, 0xc0db64c3},
                    ShapeSample{"digits", "פרק 123", hebrew, kDigits, true, 0x79692041, 7}};
}

// Returns whether shaping produced the glyphs that `sample` expects.
bool Matches(const ShapeSample& sample, fonts::ShapedLine line,
             std::span<const fonts::PositionedGlyph> glyphs) noexcept;
// Draws `glyphs` into a strip in memory and computes its checksum. If `packed`
// is not empty, also fills it with the strip in the display's format. Returns
// false if FreeType fails or draws no ink.
bool RasterLine(fonts::ShapeMemory memory, FontBytes file, std::span<const fonts::PositionedGlyph> glyphs,
                std::uint32_t& checksum, std::span<std::uint8_t> packed = {}) noexcept;
}  // namespace bn::font_tool
