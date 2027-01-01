#pragma once

#include <array>
#include <cstdint>
#include <cstdio>

#include "books/card_paths.h"
#include "fonts/card_glyphs.h"
#include "fonts/metric_cache.h"

namespace bn::firmware {

// The path of the measurement cache on the card for a body size, or for the
// shared cache of some scripted trials if the size is 0.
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

// Selects the glyph and measurement caches, and how they work. The normal book
// viewer uses the defaults. Only the commands of the scripted reader change
// them (docs/render-check.md).
struct FontPolicy {
  bool flash = true;     // Store bitmaps in the flash glyph store.
  bool card = true;      // Store bitmaps on the card.
  bool retain = true;    // Keep bitmaps in RAM across pages.
  bool metrics = true;   // Cache measurements in RAM and on the card.
  bool bySize = true;    // Use a separate measurement cache for each body size.
  bool base = true;      // Read measurements from the font partition and the flash store.
  bool keepBody = true;  // When a crowded page closes, keep its body text's glyphs longest.
  bool batch = true;     // Measure a preview's missing glyphs in one job.
  bool wide = true;      // Use the larger measurement cache.
  fonts::CardGlyphs::Reads reads = fonts::CardGlyphs::Reads::kJoined;
  fonts::CardGlyphs::Growth growth = fonts::CardGlyphs::Growth::kWhenFull;
  fonts::MetricCache::Policy replacement = fonts::MetricCache::Policy::kFifo;
};

#ifdef BN_GLYPH_TRIAL
FontPolicy ReaderFontPolicy() noexcept;
#else
constexpr FontPolicy ReaderFontPolicy() noexcept { return {}; }
#endif

}  // namespace bn::firmware
