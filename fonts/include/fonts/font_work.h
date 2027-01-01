#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "draw/kerning_table.h"
#include "fonts/glyph.h"
#include "fonts/stems.h"

namespace bn::fonts {

// The most glyphs in one selection, and the most bytes in the tables of a face
// that a trial prepares in advance.
inline constexpr auto kSelectionLimit = draw::KerningTable::kMostGlyphs;
inline constexpr std::size_t kSeedTableBytes = 2048;

// Fixed storage for the outline of one glyph. DrawGlyph() cannot align the
// stems of a glyph that needs more, and returns kTooLarge.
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

// The working memory of the font worker, apart from FreeType's heap.
struct FontWork {
  alignas(4) std::array<std::uint8_t, 8192> scratch{};
  OutlineBuffers buffers;

  // Binds the buffers for drawing. The bitmap uses `scratch`, which measurement
  // also uses. The worker never does both at once.
  void BindForDrawing(GlyphWork& glyph, Picture& picture) noexcept {
    buffers.Bind(glyph);
    picture.bytes.Bind(scratch);
  }
};

}  // namespace bn::fonts
