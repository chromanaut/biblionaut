#include "trials/font_sizes.h"

#include <algorithm>
#include <cstring>

#include "core/endian.h"
#include "fonts/font_work.h"
#include "fonts/runtime_face.h"

namespace bn::trials {

bool RuntimeSizes::Measure(FT_Face font, const fonts::RuntimeSelection& selection, fonts::RuntimeFace::Work& work,
                           std::span<std::uint8_t> storage, std::span<const std::uint16_t> pixels,
                           fonts::ParagraphTimes* times) noexcept {
  if (faces_.empty() || pixels.size() != faces_.size()) {
    return false;
  }
  for (std::size_t i = 0; i < faces_.size(); ++i) {
    if (!faces_[i].Measure(font, selection, work, storage, pixels[i], times)) {
      return false;
    }
    storage = storage.subspan(faces_[i].Tables().size());
  }
  return true;
}

draw::Face RuntimeSizes::For(std::string_view text, std::uint16_t pixels) const noexcept {
  for (const auto& face : faces_) {
    if (face.Size() == pixels) {
      return face.For(text, pixels);
    }
  }
  return {};
}

std::optional<std::uint32_t> RuntimeSizes::Handle(const draw::Glyph& glyph) const noexcept {
  for (std::size_t slot = 0; slot < faces_.size(); ++slot) {
    if (const auto index = faces_[slot].Handle(glyph)) {
      return static_cast<std::uint32_t>(slot * fonts::kSelectionLimit + *index);
    }
  }
  return std::nullopt;
}

fonts::PageGlyphs::Counts RuntimeSizes::Totals() const noexcept {
  fonts::PageGlyphs::Counts counts;
  for (const auto& face : faces_) {
    counts.hits += face.hits;
    counts.misses += face.misses;
    counts.drawn += face.drawn;
  }
  return counts;
}

void RuntimeSizes::Begin() noexcept {
  for (auto& face : faces_) {
    face.Begin();
  }
}

bool RuntimeSizes::Draw(FT_Face font, draw::GlyphStore& store, fonts::RuntimeFace::Work& work) noexcept {
  for (auto& face : faces_) {
    if (face.misses != 0 && !face.Draw(font, store, work)) {
      return false;
    }
  }
  return true;
}

bool RuntimeSizes::Request(std::uint32_t handle, draw::GlyphStore& store) noexcept {
  const auto slot = handle / fonts::kSelectionLimit;
  return slot < faces_.size() && faces_[slot].Request(handle % fonts::kSelectionLimit, store);
}

std::span<const std::uint8_t> RuntimeSizes::PictureAt(std::uint32_t handle) const noexcept {
  const auto slot = handle / fonts::kSelectionLimit;
  return slot < faces_.size() ? faces_[slot].PictureAt(handle % fonts::kSelectionLimit)
                              : std::span<const std::uint8_t>{};
}

layout::BodyRange DemandSizes::BodySizes(draw::FamilyId family) const noexcept {
  if (adjustable_ && family == draw::FamilyId{draw::FaceRole::kSerif, 0}) {
    return fonts::kRuntimeBodySizes;
  }
  return {};
}

void DemandSizes::ChooseBody(std::uint16_t pixels) noexcept {
  if (!adjustable_ || pixels_[1] == pixels) {
    return;
  }
  for (auto& face : faces_) {
    face.Reset();
  }
  attempted_.fill(false);
  used_ = 0;
  pixels_ = {SizeFor(pixels, 830), pixels, SizeFor(pixels, 1230)};
}

std::size_t DemandSizes::SavePageSeed(std::span<std::uint8_t> out) const noexcept {
  // Only a face on the page shown has hits or misses. Layout may have measured
  // other sizes for an earlier page, or for text after the end of this one.
  std::span<const std::uint8_t> tables;
  for (const auto& face : faces_) {
    if (face.hits == 0 && face.misses == 0) {
      continue;
    }
    if (!tables.empty() || face.drawn != face.misses) {
      return 0;
    }
    tables = face.Tables();
  }
  if (tables.empty() || tables.size() > fonts::kSeedTableBytes || out.size() < tables.size() + 4) {
    return 0;
  }
  std::ranges::copy(tables, out.begin());
  core::StoreLe32(out, tables.size(), selection_.SeedChecksum(tables));
  return tables.size() + 4;
}

bool DemandSizes::RestorePageSeed(std::span<const std::uint8_t> seed) noexcept {
  if (seed.size() <= 4 || seed.size() > fonts::RuntimeFace::kMaxSeedBytes || seed.size() > storage_.size() ||
      std::ranges::contains(attempted_, true)) {
    return false;
  }
  const auto resident = storage_.first(seed.size());
  if (resident.data() != seed.data()) {
    std::memmove(resident.data(), seed.data(), seed.size());
  }
  for (const auto pixels : pixels_) {
    if (Seed(pixels, resident)) {
      // The next size may overwrite the checksum, which is already verified.
      used_ = resident.size() - 4;
      return true;
    }
  }
  return false;
}

bool DemandSizes::Seed(std::uint16_t pixels, std::span<const std::uint8_t> seed) noexcept {
  for (std::size_t i = 0; i < pixels_.size(); ++i) {
    if (pixels_[i] == pixels && !attempted_[i] && faces_[i].Seed(selection_, pixels, seed)) {
      attempted_[i] = true;
      return true;
    }
  }
  return false;
}

draw::Face DemandSizes::For(std::string_view text, std::uint16_t pixels) const noexcept {
  for (std::size_t i = 0; i < pixels_.size(); ++i) {
    if (pixels_[i] != pixels) {
      continue;
    }
    auto& face = faces_[i];
    if (!attempted_[i]) {
      if (!selection_.Covers(text)) {
        return {};
      }
      // Record a failed attempt too. If a later call succeeded, the drawer would
      // draw the text in another face than the pager measured.
      attempted_[i] = true;
      worker_.MeasureSize(face, pixels, storage_.subspan(used_));
      used_ += face.Tables().size();
    }
    return face.For(text, pixels);
  }
  return {};
}

}  // namespace bn::trials
