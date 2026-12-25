#include "font/paragraph_trial.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

#include "core/arena.h"
#include "core/checksum.h"
#include "core/endian.h"
#include "draw/font.h"
#include "font/face_plan.h"
#include "font/glyph.h"
#include "font/paragraph_selection.h"
#include "font/preset.h"
#include "font/size_metrics.h"
#include "layout/face_measure.h"
#include "layout/line_placer.h"
#include "layout/paragraph_setter.h"

namespace bn::font_tool {

namespace {

void Add(std::uint32_t& sum, std::uint32_t value) {
  std::array<std::uint8_t, 4> bytes{};
  core::StoreLe32(bytes, 0, value);
  sum = core::Crc32(bytes, sum);
}

// Include the line boundaries, pen positions and pictures in reading
// order. Local glyph indices change between the two ways of preparing.
class Placement final : public layout::TextLineSink, public layout::GlyphSink {
 public:
  void OnLine(const layout::TextLine& line) noexcept override {
    if (count == lines.size()) {
      failed = true;
      return;
    }
    lines[count++] = line;
    Add(sum, line.begin);
    Add(sum, line.end);
    Add(sum, line.width);
  }
  void OnGlyph(const draw::Glyph& glyph, std::int32_t pen, std::int32_t rise) noexcept override {
    if (glyph.index == 0 || glyph.index >= indices.size()) {
      failed = true;
      return;
    }
    Add(sum, static_cast<std::uint32_t>(pen));
    Add(sum, static_cast<std::uint32_t>(rise));
    if (!seen[glyph.index]) {
      seen[glyph.index] = true;
      order[unique++] = glyph.index;
    }
    Add(sum, glyph.advance);
    Add(sum, plan.FontGlyph(indices[glyph.index]));
  }
  void OnStep(const Step&) noexcept override {}
  void OnPicture(std::int32_t, std::uint16_t) noexcept override { failed = true; }

  Placement(const draw::FacePlan& source, std::span<const std::uint32_t> selected) : plan(source), indices(selected) {}
  const draw::FacePlan& plan;
  std::span<const std::uint32_t> indices;
  std::array<layout::TextLine, 32> lines{};
  std::array<bool, kTrialGlyphs> seen{};
  std::array<std::uint32_t, kTrialGlyphs> order{};
  std::size_t count = 0;
  std::size_t unique = 0;
  std::uint32_t sum = 0;
  bool failed = false;
};

}  // namespace

bool ParagraphTrial::Page(FT_Face font, const draw::FacePlan& plan, bool full, std::size_t step, std::uint64_t (*now)(),
                          PageResult& result) {
  constexpr std::array<std::string_view, kTrialPages> kText = {
      "AV pairs and office life, for, after and before. An efficient fleet of ships took off. "
      "First  leave the office, then look for the flowers.",
      "A flight of 123 birds, a fjord and a view! A quiet light.", "An office after five. A fleet of ships."};
  if (step >= kText.size()) {
    return false;
  }
  const auto text = kText[step];
  result = {};
  const auto start = now();
  if (!full || step == 0) {
    core::Arena arena(scratch.data(), scratch.size());
    const auto previous = std::span(indices).first(count);
    const auto next = SelectParagraph(plan, arena, step == 1 ? previous : previous.first(0), kTrialGlyphs,
                                      full ? std::nullopt : std::optional{text});
    if (next.empty()) {
      return false;
    }
    ParagraphFace face{next, image.FaceAt(0), previous, tables};
    FaceFile file;
    file.role = draw::FaceRole::kSans;
    if (MeasureParagraph(font, file, plan, 31, arena, work, face) != SizeMetrics::Preparation::kReady ||
        image.Open(face.tables) != draw::FontStatus::kOk) {
      return false;
    }
    std::ranges::copy(next, indices.begin());
    count = next.size();
    tableBytes = face.tables.size();
    result.measured = face.measured;
    result.scratch = arena.Used();
  }
  const auto prepared = now();
  const auto face = image.FaceAt(0);
  Placement placed(plan, std::span(indices).first(count));
  layout::FaceMeasure measure;
  measure.SetFace(0, face);
  layout::ParagraphSetter setter(nodes, records);
  if (setter.Begin({.widths = {.first = {}, .rest = 270 * layout::FaceMeasure::kUnitsToAPixel},
                    .hyphenPenalty = 0,
                    .hyphenCosts = {}},
                   measure, placed) != layout::ParagraphStatus::kOk) {
    return false;
  }
  auto rest = text;
  for (int i = 0; !rest.empty() && i < 1000; ++i) {
    rest.remove_prefix(setter.AddText(rest, 0));
  }
  bool done = false;
  for (int i = 0; !done && i < 1000; ++i) {
    done = setter.Finish();
  }
  if (!rest.empty() || !done || placed.failed || placed.count == 0) {
    return false;
  }
  layout::LinePlacer placer(measure);
  for (const auto& line : std::span(placed.lines).first(placed.count)) {
    placer.Begin(placed, 0, 0, line.spaces);
    placer.Add(text.substr(line.begin, line.end - line.begin), 0);
    if (placer.End(line.hyphen) * layout::FaceMeasure::kUnitsToAPixel != static_cast<std::int32_t>(line.width)) {
      return false;
    }
  }
  if (placed.failed || placed.unique == 0) {
    return false;
  }
  const auto laidOut = now();
  for (const auto index : std::span(placed.order).first(placed.unique)) {
    draw::Glyph glyph;
    if (!face.GlyphAt(index, glyph) ||
        DrawGlyph(font, plan.FontGlyph(indices[index]), true, picture, work) != DrawStatus::kDrawn ||
        picture.advance != glyph.advance || picture.width != glyph.width || picture.height != glyph.height ||
        picture.left != glyph.left || picture.top != glyph.top || picture.leftMoved != glyph.leftMoved ||
        picture.rightMoved != glyph.rightMoved) {
      return false;
    }
    Add(placed.sum, ChecksumOf(picture));
  }
  result.prepareUs = prepared - start;
  result.layoutUs = laidOut - prepared;
  result.drawUs = now() - laidOut;
  result.tables = tableBytes;
  result.glyphs = count;
  result.drawn = placed.unique;
  result.lines = placed.count;
  result.outline = work.Bytes();
  result.picture = picture.bytes.capacity();
  result.checksum = placed.sum;
  return true;
}

}  // namespace bn::font_tool
