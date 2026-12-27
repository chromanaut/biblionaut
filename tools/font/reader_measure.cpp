#include "font/reader_measure.h"

#include <algorithm>
#include <new>

#include "core/arena.h"
#include "core/checksum.h"
#include "core/endian.h"
#include "core/text.h"
#include "core/utf8.h"
#include "font/face_plan.h"
#include "font/glyph.h"
#include "font/paragraph_selection.h"
#include "font/preset.h"
#include "font/size_metrics.h"

namespace bn::font_tool {

ReaderMeasure::ReaderMeasure(const draw::FacePlan& plan, std::size_t heapPsramBytes) noexcept : plan_(plan) {
  // The default slot stays usable if the larger allocation fails.
  if (heapPsramBytes >= std::size_t{2} * 1024 * 1024) {
    extra_.reset(new (std::nothrow) Selection[kMore]);
  }
}

std::uint32_t ReaderMeasure::SeedChecksum(const draw::FacePlan& plan, std::span<const std::uint8_t> tables) noexcept {
  return core::Crc32(tables, core::Crc32(core::BytesOf(kSeedText), plan.ImageChecksum()));
}

std::size_t ReaderMeasure::Seed(std::span<const std::uint8_t> seed) noexcept {
  if (!plan_.IsBound() || first_.count != 0 || seed.size() <= 4 || seed.size() > kTableBytes + 4) {
    return 0;
  }
  const auto tables = seed.first(seed.size() - 4);
  if (core::LoadLe32(seed, tables.size()) != SeedChecksum(plan_, tables)) {
    return 0;
  }
  // Recreate the same local glyph numbers as the builder without storing
  // another index in the firmware or borrowing the decoder's workspace.
  alignas(std::uint32_t) std::array<std::uint8_t, kTrialGlyphs * sizeof(std::uint32_t)> bytes{};
  core::Arena arena(bytes.data(), bytes.size());
  const auto indices = SelectParagraph(plan_, arena, {}, kTrialGlyphs, kSeedText);
  if (indices.empty()) {
    return 0;
  }
  std::ranges::copy(tables, first_.tables.begin());
  if (first_.image.Open(std::span(first_.tables).first(tables.size())) != draw::FontStatus::kOk) {
    return 0;
  }
  const auto face = first_.image.FaceAt(0);
  if (first_.image.Faces() != 1 || face.Role() != draw::FaceRole::kSerif || face.Style() != 0 || face.Size() != kSize ||
      face.Glyphs() != indices.size()) {
    first_.image.Close();
    return 0;
  }
  std::ranges::copy(indices, first_.indices.begin());
  first_.count = indices.size();
  active_ = 0;
  return first_.count;
}

ReaderMeasure::Eligibility ReaderMeasure::Check(const layout::FaceMeasure& installed, std::uint16_t style,
                                                std::string_view text) noexcept {
  if (text.empty()) {
    return Eligibility::kEmpty;
  }
  const auto face = installed.FaceOf(style);
  if (!face.Held() || face.Role() != draw::FaceRole::kSerif) {
    return Eligibility::kFace;
  }
  if (face.Size() != kSize) {
    return Eligibility::kSize;
  }
  if (face.Style() != 0) {
    return Eligibility::kStyle;
  }
  if (installed.SmallCapitalsOf(style)) {
    return Eligibility::kSmallCapitals;
  }
  if (installed.LetterSpacingOf(style) != 0) {
    return Eligibility::kSpacing;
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
    if (oldstyle) {
      return Eligibility::kOldstyleFigures;
    }
    if (!ch.good || (!punctuation && c != '\n' && (c < 32 || c > 126))) {
      return Eligibility::kCharacter;
    }
    at += ch.bytes;
  }
  return Eligibility::kEligible;
}

void ReaderMeasure::Use(std::size_t slot, layout::FaceMeasure& installed) noexcept {
  active_ = slot;
  installed_ = &installed;
  runtime_.SetFace(0, At(slot).image.FaceAt(0));
}

void ReaderMeasure::Forget() noexcept {
  runtime_.SetFace(0, {});
  for (std::size_t i = 0; i < Slots(); ++i) {
    At(i).image.Close();
    At(i).count = 0;
  }
}

bool ReaderMeasure::Reuse(std::string_view text, layout::FaceMeasure& installed) noexcept {
  measured = 0;
  for (std::size_t i = 0; i < Slots(); ++i) {
    const auto slot = (active_ + i) % Slots();
    const auto indices = At(slot).Indices();
    // Include the hyphen and all substitutions for possible line cuts.
    if (!indices.empty() &&
        CollectParagraph(plan_, text, [&](std::uint32_t index) { return std::ranges::contains(indices, index); })) {
      Use(slot, installed);
      return true;
    }
  }
  return false;
}

bool ReaderMeasure::Prepare(FT_Face font, std::string_view text, Work& work, layout::FaceMeasure& installed,
                            ParagraphTimes* times) noexcept {
  measured = 0;
  const auto& previous = At(active_);
  const auto old = previous.Indices();
  // MeasureParagraph normally extends a live face. The reader reopens
  // FreeType on each miss, even when the old tables have the same size.
  if (!old.empty()) {
    const auto start = ParagraphTimes::Read(times);
    if (FT_Set_Pixel_Sizes(font, 0, kSize) != 0) {
      return false;
    }
    if (times) {
      times->size += ParagraphTimes::Read(times) - start;
    }
  }
  GlyphWork glyph;
  Picture picture;
  work.buffers.Bind(glyph, picture);
  FaceFile file;
  file.role = draw::FaceRole::kSerif;
  using Preparation = SizeMetrics::Preparation;
  const auto prepare = [&](std::size_t slot, std::span<const std::uint32_t> prefix) {
    core::Arena scratch(work.scratch.data(), work.scratch.size());
    const auto start = ParagraphTimes::Read(times);
    const auto selected = SelectParagraph(plan_, scratch, prefix, kTrialGlyphs, text);
    if (times) {
      times->selection += ParagraphTimes::Read(times) - start;
    }
    if (selected.empty()) {
      return Preparation::kLimit;
    }
    auto& target = At(slot);
    ParagraphFace face{selected, previous.image.FaceAt(0), old, target.tables};
    const auto result = MeasureParagraph(font, file, plan_, kSize, scratch, glyph, face, times);
    measured += face.measured;
    if (result != Preparation::kReady) {
      return result;
    }
    if (target.image.Open(face.tables) != draw::FontStatus::kOk) {
      target.count = 0;
      return Preparation::kFailed;
    }
    std::ranges::copy(selected, target.indices.begin());
    target.count = selected.size();
    Use(slot, installed);
    return Preparation::kReady;
  };
  // A full selection must never exclude a paragraph that fits by itself.
  // On a limit the previous tables are intact, even with just one slot.
  auto result = prepare(active_, old);
  if (result == Preparation::kLimit && !old.empty()) {
    result = prepare((active_ + 1) % Slots(), {});
  }
  return result == Preparation::kReady;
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
