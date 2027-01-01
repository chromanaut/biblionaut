#pragma once

#include <ft2build.h>  // IWYU pragma: keep (defines FT_FREETYPE_H)
#include FT_FREETYPE_H

#include <cstddef>
#include <cstdint>
#include <span>

#include "core/arena.h"
#include "draw/face_plan.h"
#include "draw/font.h"
#include "fonts/glyph.h"
#include "fonts/metric_cache.h"

namespace bn::fonts {

// The result of measuring a paragraph's glyphs.
enum class Preparation : std::uint8_t {
  kReady,
  kLimit,     // The selection or its tables are too large for the memory.
  kFailed,    // FreeType or the face plan failed.
  kNeedFont,  // The cache lacks a measurement, and the caller passed no font.
};
// How to change the glyphs of a face that is already measured.
enum class Coverage : std::uint8_t {
  kExtend,   // Keep every glyph and its number, and add the new ones.
  kReplace,  // Keep only what the new text needs. Every number may change, so
             // use this only after the last use of the old numbers.
};

// The times of one job that opens one face, in the units of `now`. A retry adds
// to the same counters.
struct ParagraphTimes {
  std::uint64_t (*now)() noexcept = nullptr;
  std::uint64_t selection = 0;
  std::uint64_t size = 0;
  std::uint64_t firstHint = 0;
  std::uint64_t laterHints = 0;
  std::uint64_t stems = 0;
  std::uint64_t tables = 0;
  std::uint64_t slowestHint = 0;
  std::size_t slowestAt = 0;  // The number of the slowest load, from one.
  std::size_t loads = 0;

  void Add(const DrawTimes& glyph) noexcept {
    auto& hint = loads == 0 ? firstHint : laterHints;
    hint += glyph.hinting;
    stems += glyph.stems;
    ++loads;
    if (loads == 1 || glyph.hinting > slowestHint) {
      slowestHint = glyph.hinting;
      slowestAt = loads;
    }
  }

  static std::uint64_t Read(const ParagraphTimes* times) noexcept { return times && times->now ? times->now() : 0; }
};

// The input and the result of MeasureParagraph().
struct ParagraphFace {
  std::span<const std::uint32_t> selected;         // The plan indices of the glyphs to measure.
  draw::Face previous;                             // The face in `tables`, which may be invalid.
  std::span<const std::uint32_t> previousIndices;  // The plan indices of its glyphs.
  std::span<std::uint8_t> tables;                  // The buffer, and then the new image in it.
  std::size_t measured = 0;                        // The glyphs that FreeType measured.
  MetricCache* cache = nullptr;                    // Optional.
  draw::LineMetrics lines{};                       // The line metrics, needed only without a font.
};
// Measures the selected glyphs of `plan` at `size`, and builds a raster image
// of the one face in `result.tables` (draw/font.h). Its glyphs have real
// measurements, and share one blank bitmap. The function copies measurements
// that the previous face has at the same size, then tries `cache`, and then
// uses FreeType.
//
// `face` may be null if `result` has a cache and line metrics. kLimit and
// kNeedFont leave the previous image unchanged.
Preparation MeasureParagraph(FT_Face face, draw::FaceId id, const draw::FacePlan& plan, std::uint16_t size,
                             core::Arena& scratch, GlyphWork& work, ParagraphFace& result,
                             ParagraphTimes* times = nullptr);

}  // namespace bn::fonts
