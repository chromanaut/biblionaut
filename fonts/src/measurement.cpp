#include "fonts/measurement.h"

#include <algorithm>

#include "draw/kerning_table.h"
#include "fonts/face_tables.h"

namespace bn::fonts {

Preparation MeasureParagraph(FT_Face face, draw::FaceId id, const draw::FacePlan& plan, std::uint16_t size,
                             core::Arena& scratch, GlyphWork& work, ParagraphFace& result, ParagraphTimes* times) {
  // The checksum identifies the actual file, including its style.
  auto* cache = result.cache;
  if (face == nullptr && (!cache || result.lines.height == 0)) {
    return Preparation::kNeedFont;
  }
  const auto start = ParagraphTimes::Read(times);
  const auto selected = result.selected;
  const auto count = selected.size();
  const auto numbers = scratch.AllocateArray<std::uint32_t>(count);
  const auto ranges = scratch.AllocateArray<Range>(count);
  const auto glyphs = scratch.AllocateArray<GlyphMetrics>(count);
  const auto joins = scratch.AllocateArray<draw::FacePlan::Ligature>(plan.Ligatures());
  const auto buffer = scratch.AllocateArray<std::uint8_t>(draw::KerningTable::WorkBytes(count));
  if (scratch.FailureCount() != 0 || buffer.empty()) {
    return Preparation::kLimit;
  }
  for (std::size_t i = 0; i < count; ++i) {
    numbers[i] = plan.FontGlyph(selected[i]);
  }
  draw::KerningTable::Classes kern;
  if (!plan.Kerning().Prepare(numbers, size, buffer, kern)) {
    return Preparation::kFailed;
  }
  std::size_t runs = 0;
  Ranges(
      count, [&](std::size_t g) { return plan.Character(selected[g]); }, [&](Range range) { ranges[runs++] = range; });
  // Preserve the plan's order. Zero as a third letter maps to zero.
  const auto local = [&](std::uint16_t index) {
    return static_cast<std::uint16_t>(std::ranges::find(selected, index) - selected.begin());
  };
  std::size_t kept = 0;
  for (std::size_t i = 0; i < joins.size(); ++i) {
    const auto row = plan.LigatureAt(i);
    const draw::FacePlan::Ligature join{local(row.first), local(row.second), local(row.third), local(row.glyph)};
    if (join.first < count && join.second < count && join.third < count && join.glyph < count) {
      joins[kept++] = join;
    }
  }

  const auto oldSize = result.previous.Size();
  const auto prepared = ParagraphTimes::Read(times);
  if (times) {
    times->tables += prepared - start;
  }
  if (face && oldSize != size) {
    if (FT_Set_Pixel_Sizes(face, 0, size) != 0) {
      return Preparation::kFailed;
    }
    if (times) {
      times->size += ParagraphTimes::Read(times) - prepared;
    }
  }
  const auto& lines = result.lines;
  auto built = face ? FaceMetrics(face, id, size)
                    : FaceHeader{.role = id.family.kind,
                                 .style = id.style,
                                 .size = size,
                                 .ascent = lines.ascent,
                                 .descent = lines.descent,
                                 .lineHeight = lines.height,
                                 .underline = lines.lines.underline,
                                 .underlineThickness = lines.lines.underlineThickness,
                                 .strikeout = lines.lines.strikeout,
                                 .strikeoutThickness = lines.lines.strikeoutThickness};
  built.kerned = !kern.table.empty();
  std::size_t blank = 0;
  for (std::size_t i = 0; i < count; ++i) {
    const auto old = result.previousIndices;
    const auto at = std::ranges::find(old, selected[i]);
    auto& glyph = glyphs[i];
    if (oldSize == size && at != old.end()) {
      draw::Glyph previous;
      if (!result.previous.GlyphAt(static_cast<std::uint32_t>(at - old.begin()), previous)) {
        return Preparation::kFailed;
      }
      glyph = {previous.advance, previous.width,     previous.height,    previous.left,
               previous.top,     previous.leftMoved, previous.rightMoved};
    } else if (!cache || !cache->Find(plan.Checksum(), numbers[i], size, glyph)) {
      // A probe without FreeType must leave the previous tables intact.
      if (!face) {
        return Preparation::kNeedFont;
      }
      Picture measured;
      DrawTimes glyphTimes{.now = times ? times->now : nullptr};
      if (MeasureGlyph(face, numbers[i], (id.style & draw::kItalic) == 0, measured, work, times ? &glyphTimes : nullptr,
                       plan.LightHint(numbers[i])) != DrawStatus::kDrawn) {
        return Preparation::kFailed;
      }
      if (times) {
        times->Add(glyphTimes);
      }
      ++result.measured;
      glyph = {measured.advance, measured.width,     measured.height,    measured.left,
               measured.top,     measured.leftMoved, measured.rightMoved};
      if (cache) {
        cache->Remember(plan.Checksum(), numbers[i], size, glyph);
      }
    }
    if (plan.Character(selected[i]) == 'x') {
      built.xHeight = static_cast<std::uint16_t>(std::max(0, static_cast<int>(glyph.top)));
    }
    blank = std::max(blank, draw::PictureBytes(glyph.width, glyph.height));
  }

  const auto writing = ParagraphTimes::Read(times);
  constexpr auto kLinesAt = kHeaderBytes + kFaceBytes;
  constexpr auto kChecksumAt = kLinesAt + kLinesBytes;
  const FaceTables tables{ranges.first(runs),        joins.first(kept), kern.firstOf, kern.secondOf,
                          std::as_bytes(kern.table), kern.firsts,       kern.seconds};
  const FaceLayout layout(kChecksumAt + 4, tables, glyphs);
  const auto bytes = layout.picturesAt + blank;
  if (bytes > result.tables.size()) {
    if (times) {
      times->tables += ParagraphTimes::Read(times) - writing;
    }
    // The old image is intact. A cache miss must still draw at its size.
    if (face && oldSize != 0 && oldSize != size && FT_Set_Pixel_Sizes(face, 0, oldSize) != 0) {
      return Preparation::kFailed;
    }
    return Preparation::kLimit;
  }
  result.tables = result.tables.first(bytes);
  std::ranges::fill(result.tables, std::uint8_t{0});
  PutHeader(result.tables, 1, 0);
  layout.Put(result.tables, kHeaderBytes, kLinesAt, built, tables, glyphs, blank);
  Put32(result.tables, 8, static_cast<std::uint32_t>(bytes));
  Put32(result.tables, kChecksumAt, LayoutChecksum(result.tables, 1, kChecksumAt));
  if (times) {
    times->tables += ParagraphTimes::Read(times) - writing;
  }
  return Preparation::kReady;
}

}  // namespace bn::fonts
