#include "font/reader_measure.h"

#include <algorithm>
#include <new>

#include "core/arena.h"
#include "core/checksum.h"
#include "core/endian.h"
#include "core/text.h"
#include "core/utf8.h"
#include "fonts/glyph.h"
#include "fonts/measurement.h"
#include "fonts/paragraph_selection.h"

namespace bn::font_tool {

ReaderMeasure::ReaderMeasure(const draw::FacePlan& plan, std::size_t heapPsramBytes) noexcept : plan_(plan) {
  // If this allocation fails, the object still has its first selection.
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
  // Select the glyphs again, in the same order as the builder did, because the
  // seed does not store their plan indices.
  alignas(std::uint32_t) std::array<std::uint8_t, fonts::kSelectionLimit * sizeof(std::uint32_t)> bytes{};
  core::Arena arena(bytes.data(), bytes.size());
  const auto indices = fonts::SelectParagraph(plan_, arena, {}, fonts::kSelectionLimit, kSeedText);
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
  // Allow only characters for which FreeType's hinter needs its Latin tables.
  // On a device, tables for another script could exhaust FreeType's memory,
  // which stops the firmware.
  for (std::size_t at = 0; at < text.size();) {
    const auto ch = core::CharacterAt(text, at);
    const auto c = ch.codePoint;
    const bool punctuation =
        c == 0x2013 || c == 0x2014 || c == 0x2018 || c == 0x2019 || c == 0x201C || c == 0x201D || c == 0x2026;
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
    // CollectParagraph() includes the glyphs that a line break can add, such as
    // the hyphen.
    if (!indices.empty() && fonts::CollectParagraph(plan_, text, [&](std::uint32_t index) {
          return std::ranges::contains(indices, index);
        })) {
      Use(slot, installed);
      return true;
    }
  }
  return false;
}

bool ReaderMeasure::Prepare(FT_Face font, std::string_view text, Work& work, layout::FaceMeasure& installed,
                            fonts::ParagraphTimes* times) noexcept {
  measured = 0;
  const auto& previous = At(active_);
  const auto old = previous.Indices();
  // `font` was just opened, and has no size yet. MeasureParagraph() sets the
  // size only if the selection has no earlier glyphs.
  if (!old.empty()) {
    const auto start = fonts::ParagraphTimes::Read(times);
    if (FT_Set_Pixel_Sizes(font, 0, kSize) != 0) {
      return false;
    }
    if (times) {
      times->size += fonts::ParagraphTimes::Read(times) - start;
    }
  }
  fonts::GlyphWork glyph;
  work.buffers.Bind(glyph);
  using Preparation = fonts::Preparation;
  const auto prepare = [&](std::size_t slot, std::span<const std::uint32_t> prefix) {
    core::Arena scratch(work.scratch.data(), work.scratch.size());
    const auto start = fonts::ParagraphTimes::Read(times);
    const auto selected = fonts::SelectParagraph(plan_, scratch, prefix, fonts::kSelectionLimit, text);
    if (times) {
      times->selection += fonts::ParagraphTimes::Read(times) - start;
    }
    if (selected.empty()) {
      return Preparation::kLimit;
    }
    auto& target = At(slot);
    fonts::ParagraphFace face{selected, previous.image.FaceAt(0), old, target.tables};
    const auto result = fonts::MeasureParagraph(font, {}, plan_, kSize, scratch, glyph, face, times);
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
  // If the paragraph does not fit with the glyphs of the active selection,
  // measure it alone, in the next slot. A failure of the first attempt leaves
  // that selection unchanged.
  auto result = prepare(active_, old);
  if (result == Preparation::kLimit && !old.empty()) {
    result = prepare((active_ + 1) % Slots(), {});
  }
  return result == Preparation::kReady;
}

void ReaderMeasure::Measure(std::string_view text, std::uint16_t style, std::span<const std::uint8_t> ends,
                            std::span<std::uint16_t> widths, std::span<std::uint16_t> hyphens,
                            std::span<std::uint16_t> lineEnds) noexcept {
  // The paragraph setter measures at most 64 pieces at a time. Use the
  // installed face if that ever changes.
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
