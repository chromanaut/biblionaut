#pragma once

#include <ft2build.h>  // IWYU pragma: keep (defines FT_FREETYPE_H)
#include FT_FREETYPE_H

#include <array>
#include <cstddef>
#include <cstdint>
#include <string_view>

#include "draw/face_plan.h"
#include "draw/font.h"
#include "draw/kerning_table.h"
#include "font/glyph.h"
#include "font/stems.h"
#include "layout/line_breaker.h"
#include "layout/paragraph_setter.h"

namespace bn::font_tool {

// One fixed selection for the host and X4 runtime.epub comparisons.
inline constexpr std::uint16_t kRuntimeSize = 31;
inline constexpr std::string_view kRuntimeSample = "abcdefghijklmnopqrstuvwxyz ATVW,. office flight waffle";
inline constexpr auto kTrialGlyphs = draw::KerningTable::kMostGlyphs;
inline constexpr std::size_t kTrialPages = 3;
inline constexpr std::size_t kDefaultPages = 6;
inline constexpr std::size_t kMixedStep = 4;
inline constexpr std::string_view kMixedText = "Café Αθήνα Москва";

struct PageResult {
  // Check the path as well as its output. The last page must reuse
  // the selection that preceded the mixed-script page.
  bool Matches(bool full, std::size_t step) const {
    constexpr std::array<std::size_t, kDefaultPages> kMeasured = {31, 8, 0, 24, 0, 0};
    return step < kMeasured.size() && fallback == (step == kMixedStep) &&
           measured == (full ? (step == 0 ? kTrialGlyphs : 0) : kMeasured[step]);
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

// One fresh object per run. Open the same upright font as the bound
// plan and call Page for each step in order without closing the font.
struct ParagraphTrial {
  bool Page(FT_Face font, const draw::FacePlan& plan, bool full, draw::Face fallback, std::size_t step,
            std::uint64_t (*now)(), PageResult& result);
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

// Supply the same fixed limits on the host and device. These buffers
// must outlive the trial. The host also runs without them as a control.
struct OutlineBuffers {
  void Bind(GlyphWork& work) {
    work.points.Bind(points);
    work.stems.edges.Bind(edges);
    work.stems.crossings.Bind(crossings);
    work.stems.stems.Bind(stems);
    work.stems.merged.Bind(merged);
    work.stems.moves.Bind(moves);
  }
  std::array<OutlinePoint, 128> points{};
  std::array<StemWork::Edge, 32> edges{};
  std::array<std::int32_t, 64> crossings{};
  std::array<StemWork::Stem, 32> stems{};
  std::array<StemWork::Stem, 32> merged{};
  std::array<std::int32_t, 128> moves{};
};

struct ParagraphBuffers : OutlineBuffers {
  void Bind(ParagraphTrial& trial) { Bind(trial.work, trial.picture); }
  void Bind(GlyphWork& work, Picture& picture) {
    OutlineBuffers::Bind(work);
    picture.bytes.Bind(pixels);
  }
  std::array<std::uint8_t, 512> pixels{};
};

}  // namespace bn::font_tool
