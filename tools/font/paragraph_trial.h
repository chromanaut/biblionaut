#pragma once

#include <ft2build.h>  // IWYU pragma: keep (defines FT_FREETYPE_H)
#include FT_FREETYPE_H

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

#include "draw/face_plan.h"
#include "draw/font.h"
#include "fonts/font_work.h"
#include "fonts/glyph.h"
#include "layout/line_breaker.h"
#include "layout/paragraph_setter.h"

namespace bn::font_tool {

// The number of steps in the paragraph check (docs/render-check.md) with the
// small plan, and with the default plan. Each step prepares, lays out, and
// draws one passage.
inline constexpr std::size_t kTrialPages = 3;
inline constexpr std::size_t kDefaultPages = 6;
// The step whose text needs the prebuilt face.
inline constexpr std::size_t kMixedStep = 4;
inline constexpr std::string_view kMixedText = "Café Αθήνα Москва";

struct PageResult {
  // Returns whether `step` measured the expected number of new glyphs, and used
  // the prebuilt face only for the mixed text. The last step must reuse the
  // glyphs that the check measured before the mixed text.
  bool Matches(bool full, std::size_t step) const {
    constexpr std::array<std::size_t, kDefaultPages> kMeasured = {31, 8, 0, 24, 0, 0};
    return step < kMeasured.size() && fallback == (step == kMixedStep) &&
           measured == (full ? (step == 0 ? fonts::kSelectionLimit : 0) : kMeasured[step]);
  }

  bool fallback = false;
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

// The working memory of one run. Use a new object for each run, and call Page()
// for each step in order with one open face of the plan's font. The font must
// be upright.
struct ParagraphTrial {
  // Runs `step` and fills in `result`. With `full`, step 0 prepares every glyph
  // of the plan. Returns false if any part fails.
  bool Page(FT_Face font, const draw::FacePlan& plan, bool full, draw::Face fallback, std::size_t step,
            std::uint64_t (*now)(), PageResult& result);
  alignas(4) std::array<std::uint8_t, 8192> scratch{};
  std::array<std::uint8_t, 4096> tables{};
  std::array<std::uint32_t, fonts::kSelectionLimit> indices{};
  std::array<layout::LineBreaker::Node, 64> nodes{};
  std::array<layout::ParagraphSetter::Record, 192> records{};
  std::size_t count = 0;
  std::size_t tableBytes = 0;
  draw::FontImage image;
  fonts::GlyphWork work;
  fonts::Picture picture;
};

// Fixed buffers in place of the growable ones, so that drawing allocates
// nothing outside FreeType.
struct ParagraphBuffers : fonts::OutlineBuffers {
  void Bind(ParagraphTrial& trial) { Bind(trial.work, trial.picture); }
  void Bind(fonts::GlyphWork& work, fonts::Picture& picture) {
    fonts::OutlineBuffers::Bind(work);
    picture.bytes.Bind(pixels);
  }
  std::array<std::uint8_t, 512> pixels{};
};

}  // namespace bn::font_tool
