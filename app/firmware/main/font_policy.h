#pragma once

#include <array>
#include <cstdint>
#include <cstdio>

#include "books/card_paths.h"
#include "font/card_glyphs.h"
#include "font/metric_cache.h"

namespace bn::firmware {

// The zero-size control and the per-size trial never overwrite one another.
struct MetricPath {
  explicit MetricPath(std::uint16_t body) noexcept {
    if (body == 0) {
      std::snprintf(path.data(), path.size(), "%.*s/metrics.bin", static_cast<int>(reader::kCardRoot.size()),
                    reader::kCardRoot.data());
    } else {
      std::snprintf(path.data(), path.size(), "%.*s/m%u.bin", static_cast<int>(reader::kCardRoot.size()),
                    reader::kCardRoot.data(), unsigned{body});
    }
  }
  std::array<char, reader::kCardRoot.size() + sizeof("/metrics.bin")> path{};
};

// The ordinary reader uses all three tiers. Only the isolated USB
// comparisons can disable a tier or vary its admission and read policy.
struct FontPolicy {
  bool flash = true;
  bool card = true;
  bool retain = true;
  bool metrics = true;
  bool bySize = true;
  bool base = true;
  bool keepBody = true;
  bool batch = true;
  bool wide = true;
  font_tool::CardGlyphs::Reads reads = font_tool::CardGlyphs::Reads::kJoined;
  font_tool::CardGlyphs::Growth growth = font_tool::CardGlyphs::Growth::kWhenFull;
  font_tool::MetricCache::Policy replacement = font_tool::MetricCache::Policy::kFifo;
};

#ifdef BN_GLYPH_TRIAL
FontPolicy ReaderFontPolicy() noexcept;
#else
constexpr FontPolicy ReaderFontPolicy() noexcept { return {}; }
#endif

}  // namespace bn::firmware
