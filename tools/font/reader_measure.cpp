#include "font/reader_measure.h"

#include <algorithm>

#include "core/arena.h"
#include "core/utf8.h"
#include "font/face_plan.h"
#include "font/glyph.h"
#include "font/paragraph_selection.h"
#include "font/preset.h"
#include "font/size_metrics.h"

namespace bn::font_tool {

bool ReaderMeasure::Eligible(const layout::FaceMeasure& installed, std::uint16_t style,
                             std::string_view text) noexcept {
  const auto face = installed.FaceOf(style);
  if (text.empty() || !face.Held() || face.Role() != draw::FaceRole::kSerif || face.Size() != 30 || face.Style() != 0 ||
      installed.SmallCapitalsOf(style) || installed.LetterSpacingOf(style) != 0) {
    return false;
  }
  // Stay within the pinned font's Latin hinter tables. FreeType can
  // stop the device if another script exhausts its region.
  for (std::size_t at = 0; at < text.size();) {
    const auto ch = core::CharacterAt(text, at);
    const auto c = ch.codePoint;
    const bool punctuation =
        c == 0x2013 || c == 0x2014 || c == 0x2018 || c == 0x2019 || c == 0x201C || c == 0x201D || c == 0x2026;
    // Old-style figures change only how the digits are measured.
    const bool oldstyle = c >= '0' && c <= '9' && installed.OldstyleFiguresOf(style);
    if (!ch.good || oldstyle || (!punctuation && (c < 32 || c > 126))) {
      return false;
    }
    at += ch.bytes;
  }
  return true;
}

bool ReaderMeasure::Prepare(FT_Face font, const draw::FacePlan& plan, std::string_view text, Work& work,
                            layout::FaceMeasure& installed) noexcept {
  measured = 0;
  core::Arena scratch(work.scratch.data(), work.scratch.size());
  const auto selected = SelectParagraph(plan, scratch, {}, kTrialGlyphs, text);
  if (selected.empty()) {
    return false;
  }
  runtime_.SetFace(0, {});
  image_.Close();
  GlyphWork glyph;
  Picture picture;
  work.buffers.Bind(glyph, picture);
  FaceFile file;
  file.role = draw::FaceRole::kSerif;
  ParagraphFace face{selected, {}, {}, tables_};
  if (MeasureParagraph(font, file, plan, 30, scratch, glyph, face) != SizeMetrics::Preparation::kReady ||
      image_.Open(face.tables) != draw::FontStatus::kOk) {
    return false;
  }
  measured = face.measured;
  installed_ = &installed;
  runtime_.SetFace(0, image_.FaceAt(0));
  return true;
}

void ReaderMeasure::Measure(std::string_view text, std::uint16_t style, std::span<const std::uint8_t> ends,
                            std::span<std::uint16_t> widths, std::span<std::uint16_t> hyphens,
                            std::span<std::uint16_t> lineEnds) noexcept {
  // The setter asks for at most 64 pieces. Fall back even if that limit
  // changes. A disagreement must never change a saved page boundary.
  std::array<std::uint16_t, 64> pieces{};
  std::array<std::uint16_t, 64> breaks{};
  std::array<std::uint16_t, 64> last{};
  if (ends.size() > pieces.size() || widths.size() > pieces.size() || hyphens.size() > pieces.size() ||
      lineEnds.size() > pieces.size()) {
    ++differences;
    installed_->Measure(text, style, ends, widths, hyphens, lineEnds);
    return;
  }
  const auto w = std::span(pieces).first(widths.size());
  const auto h = std::span(breaks).first(hyphens.size());
  const auto l = std::span(last).first(lineEnds.size());
  installed_->Measure(text, style, ends, w, h, l);
  runtime_.Measure(text, 0, ends, widths, hyphens, lineEnds);
  ++checks;
  if (!std::ranges::equal(w, widths) || !std::ranges::equal(h, hyphens) || !std::ranges::equal(l, lineEnds)) {
    ++differences;
    std::ranges::copy(w, widths.begin());
    std::ranges::copy(h, hyphens.begin());
    std::ranges::copy(l, lineEnds.begin());
  }
}

std::uint16_t ReaderMeasure::SpaceWidth(std::uint16_t style) noexcept {
  const auto width = runtime_.SpaceWidth(0);
  const auto installed = installed_->SpaceWidth(style);
  ++checks;
  if (width != installed) {
    ++differences;
    return installed;
  }
  return width;
}

}  // namespace bn::font_tool
