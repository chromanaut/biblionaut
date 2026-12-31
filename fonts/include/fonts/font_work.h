#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "draw/kerning_table.h"
#include "fonts/glyph.h"
#include "fonts/stems.h"

namespace bn::fonts {

inline constexpr auto kSelectionLimit = draw::KerningTable::kMostGlyphs;
inline constexpr std::size_t kSeedTableBytes = 2048;

// Fixed storage for one glyph outline on both host and device.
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

struct FontWork {
  alignas(4) std::array<std::uint8_t, 8192> scratch{};
  OutlineBuffers buffers;

  // Layout and drawing run separately. Reuse the kerning workspace
  // for the packed glyph picture.
  void BindForDrawing(GlyphWork& glyph, Picture& picture) noexcept {
    buffers.Bind(glyph);
    picture.bytes.Bind(scratch);
  }
};

}  // namespace bn::fonts
