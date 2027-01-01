#include "font/kerning.h"

#include <algorithm>
#include <bit>
#include <map>
#include <span>
#include <utility>
#include <vector>

#include "core/checksum.h"
#include "core/endian.h"
#include "draw/kerning_table.h"
#include "font/opentype.h"

namespace bn::font_tool {

namespace {

// The most classes of each kind in a face. A byte holds a class's number, and
// class 0 is for glyphs without kerning.
constexpr std::size_t kMostClasses = 255;

// Converts the font's units to quarters of a pixel, and rounds halves away from
// zero.
std::int32_t Quarters(std::int32_t units, std::uint16_t size, std::uint32_t unitsToTheEm) {
  if (unitsToTheEm == 0) {
    return 0;
  }
  const std::int64_t amount = units;
  const std::int64_t far = (amount < 0 ? -amount : amount) * 8 * size;
  const auto rounded = (far + unitsToTheEm) / (std::int64_t{2} * unitsToTheEm);
  const auto quarters = static_cast<std::int32_t>(std::min<std::int64_t>(rounded, INT32_MAX));
  return units < 0 ? -quarters : quarters;
}

// Returns the size of a value record, in bytes: two for each field that
// `format` includes.
std::size_t ValueBytes(std::uint16_t format) {
  return std::size_t{2} * static_cast<std::size_t>(std::popcount(format & 0xFFU));
}

// The fields of a value record that move glyphs horizontally.
struct Value {
  std::int32_t xPlacement = 0;
  std::int32_t xAdvance = 0;
};
Value ReadValue(const Table& table, std::size_t at, std::uint16_t format) {
  Value value;
  if ((format & 0x0001U) != 0) {
    value.xPlacement = table.S16(at);
    at += 2;
  }
  if ((format & 0x0002U) != 0) {
    at += 2;  // The vertical placement.
  }
  if ((format & 0x0004U) != 0) {
    value.xAdvance = table.S16(at);
  }
  return value;
}

// One subtable of pair adjustments.
struct PairSubtable {
  std::size_t at = 0;
  std::uint16_t format = 0;
  std::uint16_t valueFormat1 = 0;
  std::uint16_t valueFormat2 = 0;
  std::vector<std::int32_t> coverage;
  // Only a table of classes (format 2) has these.
  std::vector<std::uint16_t> class1;
  std::vector<std::uint16_t> class2;
  std::uint16_t class1Count = 0;
  std::uint16_t class2Count = 0;
};

struct PairLookup {
  std::uint16_t flag = 0;
  std::vector<PairSubtable> subtables;
};

// GDEF's glyph classes.
constexpr std::uint16_t kBaseGlyph = 1;
constexpr std::uint16_t kLigature = 2;
constexpr std::uint16_t kMark = 3;

// Returns whether a lookup with `flag` skips glyphs of GDEF's class
// `glyphClass`. A lookup that skips only some marks counts as one that skips
// all of them, because the choice of marks matters for placing marks on
// letters, and not for kerning.
bool PassedOver(std::uint16_t flag, std::uint16_t glyphClass) {
  constexpr unsigned kIgnoreBaseGlyphs = 0x0002;
  constexpr unsigned kIgnoreLigatures = 0x0004;
  constexpr unsigned kIgnoreMarks = 0x0008;
  constexpr unsigned kSomeMarks = 0xFF10;  // The mark filtering set flag, and the mark attachment class.
  return (glyphClass == kBaseGlyph && (flag & kIgnoreBaseGlyphs) != 0) ||
         (glyphClass == kLigature && (flag & kIgnoreLigatures) != 0) ||
         (glyphClass == kMark && (flag & (kIgnoreMarks | kSomeMarks)) != 0);
}

// Reads lookup `index`. Returns false if any of its subtables is not a pair
// adjustment.
bool ReadPairLookup(const Table& gpos, std::uint16_t index, PairLookup& lookup) {
  constexpr std::uint16_t kPairAdjustment = 2;
  constexpr std::uint16_t kExtension = 9;
  const std::size_t list = gpos.U16(8);
  if (list == 0 || index >= gpos.U16(list)) {
    return false;
  }
  const std::size_t at = list + gpos.U16(list + 2 + (std::size_t{2} * index));
  const std::uint16_t type = gpos.U16(at);
  lookup.flag = gpos.U16(at + 2);
  const std::uint16_t count = gpos.U16(at + 4);
  for (std::size_t i = 0; i < count && !gpos.Damaged(); ++i) {
    std::size_t sub = at + gpos.U16(at + 6 + (2 * i));
    std::uint16_t kind = type;
    if (type == kExtension) {
      // An extension holds the subtable's real type and a 32-bit offset to it.
      kind = gpos.U16(sub + 2);
      sub += gpos.U32(sub + 4);
    }
    if (kind != kPairAdjustment) {
      return false;
    }
    PairSubtable pairs;
    pairs.at = sub;
    pairs.format = gpos.U16(sub);
    pairs.valueFormat1 = gpos.U16(sub + 4);
    pairs.valueFormat2 = gpos.U16(sub + 6);
    pairs.coverage = Coverage(gpos, sub + gpos.U16(sub + 2));
    if (pairs.format == 2) {
      pairs.class1 = Classes(gpos, sub + gpos.U16(sub + 8));
      pairs.class2 = Classes(gpos, sub + gpos.U16(sub + 10));
      pairs.class1Count = gpos.U16(sub + 12);
      pairs.class2Count = gpos.U16(sub + 14);
    } else if (pairs.format != 1) {
      continue;  // Ignore a subtable of an unknown format.
    }
    lookup.subtables.push_back(std::move(pairs));
  }
  return true;
}

// The kerning of one first glyph with each of the requested glyphs as the
// second.
struct Row {
  std::vector<std::int32_t> units;
  std::vector<std::uint8_t> taken;  // Whether the current lookup has adjusted the pair.
  std::size_t otherAdjustments = 0;

  void Add(std::size_t second, Value first, Value other) {
    taken[second] = 1;
    units[second] += first.xAdvance;
    if (first.xPlacement != 0 || other.xPlacement != 0 || other.xAdvance != 0) {
      ++otherAdjustments;
    }
  }
};

// Calls `emit` with each kerned pair of `glyphs`, sorted by the first glyph,
// and then by the second.
void ReadPairs(std::span<const std::uint8_t> gposBytes, std::span<const std::uint8_t> gdefBytes,
               std::span<const std::uint16_t> glyphs, FontKerning& kerning, auto emit) {
  const Table gpos(gposBytes, kerning.damaged);
  const Table gdef(gdefBytes, kerning.damaged);
  if (gpos.Empty()) {
    return;
  }
  std::vector<PairLookup> lookups;
  constexpr std::uint32_t kKern = 0x6B65726EU;  // "kern"
  for (const std::uint16_t index : FeatureLookups(gpos, kKern)) {
    PairLookup lookup;
    if (ReadPairLookup(gpos, index, lookup)) {
      lookups.push_back(std::move(lookup));
    } else {
      ++kerning.lookupsLeftOut;
    }
  }
  std::vector<std::uint16_t> glyphClass(kGlyphNumbers, 0);
  if (!gdef.Empty() && gdef.U16(4) != 0) {
    glyphClass = Classes(gdef, gdef.U16(4));
  }
  // The index of each requested glyph in `glyphs`.
  std::vector<std::int32_t> placeOf(kGlyphNumbers, -1);
  for (std::size_t i = 0; i < glyphs.size(); ++i) {
    placeOf[glyphs[i]] = static_cast<std::int32_t>(i);
  }

  Row row;
  for (const std::uint16_t first : glyphs) {
    row.units.assign(glyphs.size(), 0);
    for (const PairLookup& lookup : lookups) {
      if (PassedOver(lookup.flag, glyphClass[first])) {
        continue;
      }
      row.taken.assign(glyphs.size(), 0);
      for (const PairSubtable& sub : lookup.subtables) {
        const std::int32_t place = sub.coverage[first];
        if (place < 0 || gpos.Damaged()) {
          continue;
        }
        const std::size_t bytes1 = ValueBytes(sub.valueFormat1);
        const std::size_t bytes2 = ValueBytes(sub.valueFormat2);
        if (sub.format == 1) {
          // The pairs that begin with this glyph.
          if (place >= gpos.U16(sub.at + 8)) {
            continue;
          }
          const std::size_t set = sub.at + gpos.U16(sub.at + 10 + (std::size_t{2} * static_cast<std::size_t>(place)));
          const std::uint16_t count = gpos.U16(set);
          for (std::size_t i = 0; i < count && !gpos.Damaged(); ++i) {
            const std::size_t record = set + 2 + (i * (2 + bytes1 + bytes2));
            const std::uint16_t second = gpos.U16(record);
            const std::int32_t at = placeOf[second];
            if (at < 0 || row.taken[static_cast<std::size_t>(at)] != 0 || PassedOver(lookup.flag, glyphClass[second])) {
              continue;
            }
            row.Add(static_cast<std::size_t>(at), ReadValue(gpos, record + 2, sub.valueFormat1),
                    ReadValue(gpos, record + 2 + bytes1, sub.valueFormat2));
          }
        } else {
          // One row of values, with a value for each class of second glyphs.
          const std::uint16_t class1 = sub.class1[first];
          if (class1 >= sub.class1Count) {
            continue;
          }
          for (std::size_t at = 0; at < glyphs.size() && !gpos.Damaged(); ++at) {
            const std::uint16_t class2 = sub.class2[glyphs[at]];
            if (row.taken[at] != 0 || class2 >= sub.class2Count || PassedOver(lookup.flag, glyphClass[glyphs[at]])) {
              continue;
            }
            const std::size_t record =
                sub.at + 16 + (((std::size_t{class1} * sub.class2Count) + class2) * (bytes1 + bytes2));
            row.Add(at, ReadValue(gpos, record, sub.valueFormat1), ReadValue(gpos, record + bytes1, sub.valueFormat2));
          }
        }
      }
    }
    for (std::size_t at = 0; at < glyphs.size(); ++at) {
      if (row.units[at] != 0) {
        emit(KernedPair{.first = first, .second = glyphs[at], .units = row.units[at]});
      }
    }
  }
  kerning.otherAdjustments = row.otherAdjustments;
}

}  // namespace

FontKerning ReadKerning(std::span<const std::uint8_t> gposBytes, std::span<const std::uint8_t> gdefBytes,
                        std::span<const std::uint16_t> glyphs) {
  FontKerning kerning;
  ReadPairs(gposBytes, gdefBytes, glyphs, kerning, [&](KernedPair pair) { kerning.pairs.push_back(pair); });
  return kerning;
}

std::vector<FacePair> FacePairsOf(const FontKerning& kerning, std::span<const std::uint32_t> drawnFrom,
                                  std::uint16_t size, std::uint32_t unitsToTheEm) {
  std::vector<FacePair> pairs;
  if (unitsToTheEm == 0) {
    return pairs;
  }
  // For each glyph of the font, the face's glyphs that use it.
  std::map<std::uint32_t, std::vector<std::uint32_t>> drawnAs;
  for (std::size_t glyph = 1; glyph < drawnFrom.size(); ++glyph) {
    drawnAs[drawnFrom[glyph]].push_back(static_cast<std::uint32_t>(glyph));
  }
  for (const KernedPair& pair : kerning.pairs) {
    const auto quarters = Quarters(pair.units, size, unitsToTheEm);
    const auto firsts = drawnAs.find(pair.first);
    const auto seconds = drawnAs.find(pair.second);
    if (quarters == 0 || firsts == drawnAs.end() || seconds == drawnAs.end()) {
      continue;
    }
    for (const std::uint32_t first : firsts->second) {
      for (const std::uint32_t second : seconds->second) {
        pairs.push_back({.first = first, .second = second, .quarters = quarters});
      }
    }
  }
  return pairs;
}

KerningClasses MakeKerningClasses(std::size_t glyphs, std::span<const FacePair> pairs) {
  KerningClasses classes;
  // Keep only the last entry for each pair before counting what is clamped.
  std::map<std::pair<std::uint32_t, std::uint32_t>, std::int32_t> named;
  for (const FacePair& pair : pairs) {
    if (pair.first < glyphs && pair.second < glyphs) {
      named[{pair.first, pair.second}] = pair.quarters;
    }
  }
  std::map<std::pair<std::uint32_t, std::uint32_t>, std::int8_t> kerned;
  for (const auto& [pair, quarters] : named) {
    if (quarters == 0) {
      continue;
    }
    const std::int32_t held = std::clamp(quarters, -128, 127);
    classes.clipped += held != quarters ? 1U : 0U;
    kerned[pair] = static_cast<std::int8_t>(held);
  }
  classes.pairs = kerned.size();

  // For each glyph, the glyphs that it kerns with after it, and before it.
  // `kerned` is sorted, so these lists are too, and can be compared.
  using Others = std::vector<std::pair<std::uint32_t, std::int8_t>>;
  std::vector<Others> after(glyphs);
  std::vector<Others> before(glyphs);
  for (const auto& [pair, quarters] : kerned) {
    after[pair.first].emplace_back(pair.second, quarters);
    before[pair.second].emplace_back(pair.first, quarters);
  }
  // Numbers the distinct lists from 1, in the order of their lowest glyphs.
  const auto number = [glyphs](const std::vector<Others>& lists, std::vector<std::size_t>& of) {
    std::map<Others, std::size_t> seen;
    of.assign(glyphs, 0);
    for (std::size_t glyph = 0; glyph < glyphs; ++glyph) {
      if (!lists[glyph].empty()) {
        of[glyph] = seen.try_emplace(lists[glyph], seen.size() + 1).first->second;
      }
    }
    return seen.size();
  };
  std::vector<std::size_t> firstOf;
  std::vector<std::size_t> secondOf;
  classes.firsts = number(after, firstOf);
  classes.seconds = number(before, secondOf);
  if (classes.firsts > kMostClasses || classes.seconds > kMostClasses) {
    classes.fits = false;
    return classes;
  }
  const auto toByte = [](std::size_t value) { return static_cast<std::uint8_t>(value); };
  classes.firstOf.resize(firstOf.size());
  std::ranges::transform(firstOf, classes.firstOf.begin(), toByte);
  classes.secondOf.resize(secondOf.size());
  std::ranges::transform(secondOf, classes.secondOf.begin(), toByte);
  classes.table.assign(classes.firsts * classes.seconds, 0);
  for (const auto& [pair, quarters] : kerned) {
    classes.table[((firstOf[pair.first] - 1) * classes.seconds) + (secondOf[pair.second] - 1)] = quarters;
  }
  return classes;
}

struct KerningIndex::Builder {
  using Adjustments = std::vector<std::pair<std::uint16_t, std::int32_t>>;
  KerningIndex index;
  std::map<Adjustments, std::uint16_t> rows;
  std::map<std::uint16_t, Adjustments> columns;
  std::uint16_t first = 0;
  Adjustments row;

  void EndRow() {
    if (row.empty()) {
      return;
    }
    const auto [group, added] = rows.try_emplace(std::move(row), static_cast<std::uint16_t>(rows.size()));
    index.firsts_.push_back({first, group->second});
    // Glyphs with equal rows add the same value to a column, so the first of
    // them is enough to tell the columns apart.
    if (added) {
      for (const auto& [second, amount] : group->first) {
        columns[second].emplace_back(group->second, amount);
      }
    }
    row.clear();
  }

  void Add(KernedPair pair) {
    if (pair.first != first) {
      EndRow();
      first = pair.first;
    }
    row.emplace_back(pair.second, pair.units);
  }

  KerningIndex Finish() {
    EndRow();
    if (rows.empty()) {
      return {};
    }
    // Number the distinct columns in the order of their lowest glyphs, and
    // store one of each.
    std::vector<Adjustments> compact(rows.size());
    rows.clear();
    std::map<Adjustments, std::uint16_t> groups;
    for (auto& [glyph, list] : columns) {
      const auto [group, added] = groups.try_emplace(std::move(list), static_cast<std::uint16_t>(groups.size()));
      index.seconds_.push_back({glyph, group->second});
      if (added) {
        for (const auto& [number, amount] : group->first) {
          compact[number].emplace_back(group->second, amount);
        }
      }
    }
    index.columnCount_ = groups.size();
    index.starts_.push_back(0);
    for (const auto& list : compact) {
      for (const auto& [column, amount] : list) {
        index.columns_.push_back(column);
        index.units_.push_back(amount);
      }
      index.starts_.push_back(static_cast<std::uint32_t>(index.units_.size()));
    }
    return std::move(index);
  }
};

KerningIndex::KerningIndex(const FontKerning& kerning) {
  Builder builder;
  for (const auto& pair : kerning.pairs) {
    builder.Add(pair);
  }
  *this = builder.Finish();
}

KerningIndex KerningIndex::Read(std::span<const std::uint8_t> gpos, std::span<const std::uint8_t> gdef,
                                std::span<const std::uint16_t> glyphs) {
  Builder builder;
  FontKerning info;
  ReadPairs(gpos, gdef, glyphs, info, [&](KernedPair pair) { builder.Add(pair); });
  return builder.Finish();
}

std::vector<std::uint8_t> KerningIndex::Image(std::uint32_t font, std::span<const std::uint32_t> glyphs,
                                              std::uint32_t unitsToTheEm) const {
  using Mapped = draw::KerningTable;
  const auto rows = starts_.empty() ? 0 : starts_.size() - 1;
  if (firsts_.size() > UINT16_MAX || seconds_.size() > UINT16_MAX || unitsToTheEm == 0) {
    return {};
  }
  std::vector<std::uint8_t> bytes(Mapped::kHeaderBytes, 0);
  core::StoreLe32(bytes, 0, Mapped::kMagic);
  core::StoreLe32(bytes, 4, font);
  core::StoreLe32(bytes, 8, Mapped::GlyphChecksum(glyphs));
  core::StoreLe16(bytes, 12, static_cast<std::uint16_t>(firsts_.size()));
  core::StoreLe16(bytes, 14, static_cast<std::uint16_t>(seconds_.size()));
  core::StoreLe16(bytes, 16, static_cast<std::uint16_t>(rows));
  core::StoreLe16(bytes, 18, static_cast<std::uint16_t>(columnCount_));
  core::StoreLe32(bytes, 20, unitsToTheEm);
  // Count the classes of the complete face here, once for each size, because
  // the firmware has too little memory for that.
  for (std::uint16_t size = 1; size <= Mapped::kLargestSize; ++size) {
    if (FitsAtEverySize() || ClassesFor(glyphs, size, unitsToTheEm).fits) {
      const auto bit = size - 1U;
      bytes[Mapped::kSizesAt + bit / 8] |= static_cast<std::uint8_t>(1U << (bit % 8));
    }
  }
  const auto append16 = [&](std::uint16_t value) {
    const auto at = bytes.size();
    bytes.resize(at + 2);
    core::StoreLe16(bytes, at, value);
  };
  const auto append32 = [&](std::uint32_t value) {
    const auto at = bytes.size();
    bytes.resize(at + 4);
    core::StoreLe32(bytes, at, value);
  };
  for (const auto list : {std::span(firsts_), std::span(seconds_)}) {
    for (const auto& member : list) {
      append16(member.glyph);
      append16(member.group);
    }
  }
  // The starts of the rows, and the end of the last one. An image without rows
  // has a single 0 here.
  append32(0);
  for (std::size_t i = 1; i < starts_.size(); ++i) {
    append32(starts_[i]);
  }
  for (std::size_t i = 0; i < columns_.size(); ++i) {
    append16(columns_[i]);
    append32(static_cast<std::uint32_t>(units_[i]));
  }
  append32(core::Crc32(bytes));
  return bytes;
}

std::size_t KerningIndex::Bytes() const {
  return std::span(firsts_).size_bytes() + std::span(seconds_).size_bytes() + std::span(starts_).size_bytes() +
         std::span(columns_).size_bytes() + std::span(units_).size_bytes();
}

bool KerningIndex::FitsAtEverySize() const {
  return starts_.size() <= kMostClasses + 1 && columnCount_ <= kMostClasses;
}

KerningClasses KerningIndex::ClassesFor(std::span<const std::uint32_t> drawnFrom, std::uint16_t size,
                                        std::uint32_t unitsToTheEm) const {
  // One glyph represents each selected class. Choosing the face's lowest glyph
  // makes MakeKerningClasses() number the classes as it does for the face's
  // full list of pairs, even if two classes merge.
  struct Group {
    std::uint32_t first = 0;
    std::size_t count = 0;
  };
  struct Selection {
    std::map<std::uint16_t, Group> groups;
    std::vector<std::uint32_t> representative;
  };
  const auto select = [drawnFrom](const std::vector<Member>& members) {
    Selection selected;
    selected.representative.resize(drawnFrom.size());
    for (std::size_t i = 1; i < drawnFrom.size(); ++i) {
      const auto at = std::ranges::lower_bound(members, drawnFrom[i], {}, &Member::glyph);
      if (at != members.end() && at->glyph == drawnFrom[i]) {
        auto& group = selected.groups[at->group];
        if (group.count == 0) {
          group.first = static_cast<std::uint32_t>(i);
        }
        ++group.count;
        selected.representative[i] = group.first;
      }
    }
    return selected;
  };
  const auto firsts = select(firsts_);
  const auto seconds = select(seconds_);
  std::vector<FacePair> pairs;
  std::size_t total = 0;
  std::size_t clipped = 0;
  for (const auto& [row, first] : firsts.groups) {
    const auto end = starts_[row + 1U];
    for (auto i = starts_[row]; i < end; ++i) {
      const auto at = seconds.groups.find(columns_[i]);
      if (at == seconds.groups.end()) {
        continue;
      }
      const auto quarters = Quarters(units_[i], size, unitsToTheEm);
      if (quarters != 0) {
        pairs.push_back({first.first, at->second.first, quarters});
        const auto count = first.count * at->second.count;
        total += count;
        if (quarters < -128 || quarters > 127) {
          clipped += count;
        }
      }
    }
  }
  auto result = MakeKerningClasses(drawnFrom.size(), pairs);
  result.pairs = total;
  result.clipped = clipped;
  if (result.fits) {
    for (std::size_t i = 1; i < drawnFrom.size(); ++i) {
      result.firstOf[i] = result.firstOf[firsts.representative[i]];
      result.secondOf[i] = result.secondOf[seconds.representative[i]];
    }
  }
  return result;
}

}  // namespace bn::font_tool
