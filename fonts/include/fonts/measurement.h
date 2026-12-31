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

// kNeedFont is specific to a probe without FreeType. A limit on
// table bytes cannot be cured by reopening the same font.
enum class Preparation : std::uint8_t { kReady, kLimit, kFailed, kNeedFont };
// Replace only at a paragraph boundary after consuming all local
// glyph indices. A successful replacement may renumber every glyph.
enum class Coverage : std::uint8_t { kExtend, kReplace };

// One worker opening one face. A retry with a smaller selection adds
// to the same counters. Count the first load even for glyph zero or a
// clock that reads zero elapsed ticks. The slowest load may come later.
struct ParagraphTimes {
  std::uint64_t (*now)() noexcept = nullptr;
  std::uint64_t selection = 0;
  std::uint64_t size = 0;
  std::uint64_t firstHint = 0;
  std::uint64_t laterHints = 0;
  std::uint64_t stems = 0;
  std::uint64_t tables = 0;
  std::uint64_t slowestHint = 0;
  std::size_t slowestAt = 0;  // One-based load number.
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

// Build a single layout image directly in the caller's buffer. On a
// limit the old image is untouched. At the same size, reuse measurements
// by full plan index even when the new local order differs.
struct ParagraphFace {
  std::span<const std::uint32_t> selected;
  draw::Face previous;
  std::span<const std::uint32_t> previousIndices;
  std::span<std::uint8_t> tables;
  std::size_t measured = 0;
  MetricCache* cache = nullptr;
  draw::LineMetrics lines{};
};
Preparation MeasureParagraph(FT_Face face, draw::FaceId id, const draw::FacePlan& plan, std::uint16_t size,
                             core::Arena& scratch, GlyphWork& work, ParagraphFace& result,
                             ParagraphTimes* times = nullptr);

}  // namespace bn::fonts
