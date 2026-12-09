#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

// Writes the tables in which a font stores its kerning and its ligatures (GPOS
// and GSUB of the OpenType specification), one number at a time from the
// description of their layout, for the tests of how the font builder reads
// them. Nothing here shares the builder's code.

namespace bn::test {

using TableBytes = std::vector<std::uint8_t>;

inline void Put16(TableBytes& out, std::uint32_t value) {
  out.push_back(static_cast<std::uint8_t>(value >> 8U));
  out.push_back(static_cast<std::uint8_t>(value));
}
inline void Put32(TableBytes& out, std::uint32_t value) {
  Put16(out, value >> 16U);
  Put16(out, value & 0xFFFFU);
}
inline void Set16(TableBytes& out, std::size_t at, std::uint32_t value) {
  out[at] = static_cast<std::uint8_t>(value >> 8U);
  out[at + 1] = static_cast<std::uint8_t>(value);
}
inline void Append(TableBytes& out, const TableBytes& more) { out.insert(out.end(), more.begin(), more.end()); }

// A coverage table of `glyphs`, which are in order: as a list, or as ranges of
// consecutive glyphs.
inline TableBytes Coverage(const std::vector<std::uint16_t>& glyphs, bool asRanges = false) {
  TableBytes out;
  if (!asRanges) {
    Put16(out, 1);
    Put16(out, static_cast<std::uint32_t>(glyphs.size()));
    for (const std::uint16_t glyph : glyphs) {
      Put16(out, glyph);
    }
    return out;
  }
  struct Range {
    std::uint16_t first;
    std::uint16_t last;
    std::size_t place;
  };
  std::vector<Range> ranges;
  for (std::size_t i = 0; i < glyphs.size(); ++i) {
    if (!ranges.empty() && ranges.back().last + 1 == glyphs[i]) {
      ranges.back().last = glyphs[i];
    } else {
      ranges.push_back({glyphs[i], glyphs[i], i});
    }
  }
  Put16(out, 2);
  Put16(out, static_cast<std::uint32_t>(ranges.size()));
  for (const Range& range : ranges) {
    Put16(out, range.first);
    Put16(out, range.last);
    Put16(out, static_cast<std::uint32_t>(range.place));
  }
  return out;
}

// A table of classes: a range for each glyph, or a list of classes from the
// first glyph named to the last, with 0 for the glyphs between them that are
// not named.
inline TableBytes Classes(const std::map<std::uint16_t, std::uint16_t>& classOf, bool asList = false) {
  TableBytes out;
  if (asList && !classOf.empty()) {
    const std::uint16_t first = classOf.begin()->first;
    const std::uint16_t last = classOf.rbegin()->first;
    Put16(out, 1);
    Put16(out, first);
    Put16(out, static_cast<std::uint32_t>(last - first + 1));
    for (std::uint32_t glyph = first; glyph <= last; ++glyph) {
      const auto found = classOf.find(static_cast<std::uint16_t>(glyph));
      Put16(out, found == classOf.end() ? 0U : found->second);
    }
    return out;
  }
  Put16(out, 2);
  Put16(out, static_cast<std::uint32_t>(classOf.size()));
  for (const auto& [glyph, value] : classOf) {
    Put16(out, glyph);
    Put16(out, glyph);
    Put16(out, value);
  }
  return out;
}

// A lookup: its type, its flag, and its subtables. A lookup written as an
// extension has the table's type for extensions, and holds the offset of each
// subtable of `type`.
struct Lookup {
  std::uint16_t type = 2;
  std::uint16_t flag = 0;
  std::vector<TableBytes> subtables;
  bool extension = false;
};

// A script and the features of its default language, each a tag and the lookups
// that it names. A script with no features has no default language. A script
// may also have one other language, with its own features. `otherLanguage` is
// empty for a script that does not.
struct Feature {
  std::string tag;
  std::vector<std::uint16_t> lookups;
};
struct Script {
  std::string tag;
  std::vector<Feature> features;
  std::vector<Feature> otherLanguage;
};

inline void PutTag(TableBytes& out, const std::string& tag) {
  for (std::size_t i = 0; i < 4; ++i) {
    out.push_back(static_cast<std::uint8_t>(i < tag.size() ? tag[i] : ' '));
  }
}

// A GPOS or a GSUB table of `scripts` and `lookups`. The two tables have the
// same layout, and `extensionType` is the type of a lookup written as an
// extension: 9 in GPOS and 7 in GSUB.
inline TableBytes LayoutTable(const std::vector<Script>& scripts, const std::vector<Lookup>& lookups,
                              std::uint16_t extensionType) {
  // Every feature of every script, in order: a script's features are numbered
  // from where the previous scripts' features end.
  std::vector<Feature> features;
  for (const Script& script : scripts) {
    features.insert(features.end(), script.features.begin(), script.features.end());
    features.insert(features.end(), script.otherLanguage.begin(), script.otherLanguage.end());
  }
  TableBytes out;
  Put32(out, 0x00010000U);
  Put16(out, 10);  // The scripts follow the header.
  Put16(out, 0);   // The features and the lookups: set below.
  Put16(out, 0);

  // The scripts.
  const std::size_t scriptList = out.size();
  Put16(out, static_cast<std::uint32_t>(scripts.size()));
  const std::size_t scriptRecords = out.size();
  out.resize(out.size() + (6 * scripts.size()), 0);
  std::size_t feature = 0;
  for (std::size_t s = 0; s < scripts.size(); ++s) {
    TableBytes record;
    PutTag(record, scripts[s].tag);
    Put16(record, static_cast<std::uint32_t>(out.size() - scriptList));
    std::copy(record.begin(), record.end(), out.begin() + static_cast<std::ptrdiff_t>(scriptRecords + (6 * s)));
    // The offset of the script's default language, or 0 if it has none. Then
    // the record of its other language, if it has one, and then the languages
    // themselves.
    const std::size_t script = out.size();
    const bool other = !scripts[s].otherLanguage.empty();
    Put16(out, 0);
    Put16(out, other ? 1U : 0U);
    const std::size_t otherRecord = out.size();
    if (other) {
      PutTag(out, "TRK ");
      Put16(out, 0);
    }
    const auto language = [&](const std::vector<Feature>& its) {
      Put16(out, 0);
      Put16(out, 0xFFFF);  // No required feature.
      Put16(out, static_cast<std::uint32_t>(its.size()));
      for (std::size_t f = 0; f < its.size(); ++f) {
        Put16(out, static_cast<std::uint32_t>(feature++));
      }
    };
    if (!scripts[s].features.empty()) {
      Set16(out, script, static_cast<std::uint32_t>(out.size() - script));
      language(scripts[s].features);
    }
    if (other) {
      Set16(out, otherRecord + 4, static_cast<std::uint32_t>(out.size() - script));
      language(scripts[s].otherLanguage);
    }
  }

  // The features.
  const std::size_t featureList = out.size();
  Set16(out, 6, static_cast<std::uint32_t>(featureList));
  Put16(out, static_cast<std::uint32_t>(features.size()));
  const std::size_t featureRecords = out.size();
  out.resize(out.size() + (6 * features.size()), 0);
  for (std::size_t f = 0; f < features.size(); ++f) {
    TableBytes record;
    PutTag(record, features[f].tag);
    Put16(record, static_cast<std::uint32_t>(out.size() - featureList));
    std::copy(record.begin(), record.end(), out.begin() + static_cast<std::ptrdiff_t>(featureRecords + (6 * f)));
    Put16(out, 0);
    Put16(out, static_cast<std::uint32_t>(features[f].lookups.size()));
    for (const std::uint16_t lookup : features[f].lookups) {
      Put16(out, lookup);
    }
  }

  // The lookups.
  const std::size_t lookupList = out.size();
  Set16(out, 8, static_cast<std::uint32_t>(lookupList));
  Put16(out, static_cast<std::uint32_t>(lookups.size()));
  const std::size_t lookupOffsets = out.size();
  out.resize(out.size() + (2 * lookups.size()), 0);
  for (std::size_t l = 0; l < lookups.size(); ++l) {
    const Lookup& lookup = lookups[l];
    const std::size_t at = out.size();
    Set16(out, lookupOffsets + (2 * l), static_cast<std::uint32_t>(at - lookupList));
    Put16(out, lookup.extension ? extensionType : lookup.type);
    Put16(out, lookup.flag);
    Put16(out, static_cast<std::uint32_t>(lookup.subtables.size()));
    const std::size_t offsets = out.size();
    out.resize(out.size() + (2 * lookup.subtables.size()), 0);
    for (std::size_t i = 0; i < lookup.subtables.size(); ++i) {
      Set16(out, offsets + (2 * i), static_cast<std::uint32_t>(out.size() - at));
      if (lookup.extension) {
        Put16(out, 1);
        Put16(out, lookup.type);
        Put32(out, 8);  // The subtable follows these eight bytes directly.
      }
      Append(out, lookup.subtables[i]);
    }
  }
  return out;
}

}  // namespace bn::test
