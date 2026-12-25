#pragma once

#include <ft2build.h>  // IWYU pragma: keep (defines FT_FREETYPE_H)
#include FT_FREETYPE_H

#include <array>
#include <cstddef>
#include <cstdint>

#include "draw/face_plan.h"
#include "draw/font.h"
#include "draw/kerning_table.h"
#include "font/glyph.h"
#include "layout/line_breaker.h"
#include "layout/paragraph_setter.h"

namespace bn::font_tool {

inline constexpr auto kTrialGlyphs = draw::KerningTable::kMostGlyphs;
inline constexpr std::size_t kTrialPages = 3;

struct PageResult {
  std::uint64_t prepareUs = 0;
  std::uint64_t layoutUs = 0;
  std::uint64_t drawUs = 0;
  std::size_t measured = 0;
  std::size_t scratch = 0;
  std::size_t tables = 0;
  std::size_t glyphs = 0;
  std::size_t drawn = 0;
  std::size_t lines = 0;
  std::size_t outline = 0;
  std::size_t picture = 0;
  std::uint32_t checksum = 0;
};

// One fresh object per run. Open the same upright font as the bound
// plan and call Page for each step in order without closing the font.
struct ParagraphTrial {
  bool Page(FT_Face font, const draw::FacePlan& plan, bool full, std::size_t step, std::uint64_t (*now)(),
            PageResult& result);
  alignas(4) std::array<std::uint8_t, 8192> scratch{};
  std::array<std::uint8_t, 4096> tables{};
  std::array<std::uint32_t, kTrialGlyphs> indices{};
  std::array<layout::LineBreaker::Node, 64> nodes{};
  std::array<layout::ParagraphSetter::Record, 192> records{};
  std::size_t count = 0;
  std::size_t tableBytes = 0;
  draw::FontImage image;
  GlyphWork work;
  Picture picture;
};

}  // namespace bn::font_tool
