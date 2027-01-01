#include "font/small_capitals.h"

#include "font/opentype.h"

namespace bn::font_tool {

FontSubstitutes ReadSubstitutes(std::span<const std::uint8_t> gsubBytes, std::uint32_t feature,
                                std::span<const std::uint16_t> glyphs) {
  constexpr std::uint16_t kSingleSubstitution = 1;
  constexpr std::uint16_t kExtension = 7;
  FontSubstitutes found;
  found.glyphs.assign(glyphs.size(), 0);
  const Table gsub(gsubBytes, found.damaged);
  if (gsub.Empty()) {
    return found;
  }
  // Each glyph after the lookups so far, and whether one of them substituted
  // it.
  std::vector<std::uint16_t> now(glyphs.begin(), glyphs.end());
  std::vector<bool> changed(glyphs.size(), false);
  const std::size_t list = gsub.U16(8);
  for (const std::uint16_t index : FeatureLookups(gsub, feature)) {
    if (list == 0 || index >= gsub.U16(list)) {
      continue;
    }
    const std::size_t lookup = list + gsub.U16(list + 2 + (std::size_t{2} * index));
    const std::uint16_t type = gsub.U16(lookup);
    const std::uint16_t subtables = gsub.U16(lookup + 4);
    // Whether a subtable of this lookup has covered the glyph. The later
    // subtables of the lookup then skip it.
    std::vector<bool> taken(glyphs.size(), false);
    for (std::size_t s = 0; s < subtables && !gsub.Damaged(); ++s) {
      std::size_t sub = lookup + gsub.U16(lookup + 6 + (2 * s));
      std::uint16_t kind = type;
      if (type == kExtension) {
        // An extension holds the subtable's real type and a 32-bit offset to
        // it.
        kind = gsub.U16(sub + 2);
        sub += gsub.U32(sub + 4);
      }
      const std::uint16_t form = gsub.U16(sub);
      if (kind != kSingleSubstitution || (form != 1 && form != 2)) {
        ++found.subtablesLeftOut;
        continue;
      }
      const std::vector<std::int32_t> places = Coverage(gsub, sub + gsub.U16(sub + 2));
      for (std::size_t i = 0; i < now.size() && !gsub.Damaged(); ++i) {
        const std::int32_t place = places[now[i]];
        if (taken[i] || place < 0) {
          continue;
        }
        taken[i] = true;
        if (form == 1) {
          // OpenType adds this number modulo 65,536.
          now[i] = static_cast<std::uint16_t>(now[i] + gsub.U16(sub + 4));
        } else if (place < gsub.U16(sub + 4)) {
          now[i] = gsub.U16(sub + 6 + (2 * static_cast<std::size_t>(place)));
        } else {
          continue;
        }
        changed[i] = true;
      }
    }
  }
  for (std::size_t i = 0; i < now.size(); ++i) {
    found.glyphs[i] = changed[i] && now[i] != glyphs[i] ? now[i] : std::uint16_t{0};
  }
  return found;
}

FontSubstitutes ReadSmallCapitals(std::span<const std::uint8_t> gsubBytes, std::span<const std::uint16_t> glyphs) {
  return ReadSubstitutes(gsubBytes, kSmallCapitalsFeature, glyphs);
}

FontSubstitutes ReadOldstyleFigures(std::span<const std::uint8_t> gsubBytes, std::span<const std::uint16_t> glyphs) {
  return ReadSubstitutes(gsubBytes, kOldstyleFiguresFeature, glyphs);
}

}  // namespace bn::font_tool
