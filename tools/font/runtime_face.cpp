#include "font/runtime_face.h"

#include <algorithm>

#include "core/arena.h"
#include "font/face_plan.h"
#include "font/glyph.h"
#include "font/paragraph_selection.h"
#include "font/preset.h"
#include "font/size_metrics.h"

namespace bn::font_tool {
namespace {
template <class T>
auto Head(const T& glyph) noexcept {
  return draw::StoredGlyph{.advance = glyph.advance,
                           .width = glyph.width,
                           .height = glyph.height,
                           .left = glyph.left,
                           .top = glyph.top,
                           .leftMoved = glyph.leftMoved,
                           .rightMoved = glyph.rightMoved,
                           .picture = {}}
      .Head();
}
}  // namespace

bool RuntimeFace::Measure(FT_Face font, const draw::FacePlan& plan, Work& work, std::span<std::uint8_t> storage,
                          std::uint16_t pixels) noexcept {
  if (!font || pixels == 0 || !plan.IsBound() || count_ != 0) {
    return false;
  }
  core::Arena scratch(work.scratch.data(), work.scratch.size());
  const auto selected = SelectParagraph(plan, scratch, {}, indices_.size(), kRuntimeSample);
  if (selected.empty()) {
    return false;
  }
  GlyphWork glyph;
  Picture picture;
  work.buffers.Bind(glyph, picture);
  FaceFile file;
  file.role = draw::FaceRole::kSerif;
  font_tool::ParagraphFace face{selected, {}, {}, storage};
  if (MeasureParagraph(font, file, plan, pixels, scratch, glyph, face) != SizeMetrics::Preparation::kReady ||
      image_.Open(face.tables) != draw::FontStatus::kOk) {
    return false;
  }
  std::ranges::copy(selected, indices_.begin());
  plan_ = &plan;
  count_ = selected.size();
  tables_ = face.tables;
  return true;
}

draw::Face RuntimeFace::For(std::string_view text, std::uint16_t pixels) const noexcept {
  const auto indices = std::span(indices_).first(count_);
  const auto selected = [indices](std::uint32_t index) { return std::ranges::binary_search(indices, index); };
  if (!plan_ || pixels != Size() || text.empty() || !CollectParagraph(*plan_, text, selected, true)) {
    return {};
  }
  return image_.FaceAt(0);
}

std::optional<std::uint32_t> RuntimeFace::Handle(const draw::Glyph& glyph) const noexcept {
  // The runtime tables and their shared blank picture stay in memory
  // while the viewer runs. Only this image owns that picture.
  draw::Glyph local;
  if (glyph.picture.empty() || glyph.index >= count_ || !image_.FaceAt(0).GlyphAt(glyph.index, local) ||
      local.picture.data() != glyph.picture.data()) {
    return std::nullopt;
  }
  return glyph.index;
}

draw::GlyphKey RuntimeFace::Key(std::size_t index) const noexcept {
  return {.font = plan_->Checksum(),
          .glyph = plan_->FontGlyph(indices_[index]),
          .size = Size(),
          .rules = SizeMetrics::kRules};
}

void RuntimeFace::Begin() noexcept {
  pictures_.fill({});
  needed_.fill(false);
  hits = misses = drawn = 0;
}

bool RuntimeFace::Find(std::size_t index, draw::GlyphStore& store) noexcept {
  draw::Glyph glyph;
  draw::StoredGlyph stored;
  if (!draw::StoredGlyph::Read(store.Find(Key(index)), stored) ||
      !image_.FaceAt(0).GlyphAt(static_cast<std::uint32_t>(index), glyph) || stored.Head() != Head(glyph) ||
      stored.picture.empty()) {
    return false;
  }
  pictures_[index] = stored.picture;
  return true;
}

bool RuntimeFace::Request(std::uint32_t index, draw::GlyphStore& store) noexcept {
  if (index == 0 || index >= count_ || plan_->FontGlyph(indices_[index]) == 0) {
    return false;
  }
  if (!needed_[index]) {
    needed_[index] = true;
    if (Find(index, store)) {
      ++hits;
    } else {
      ++misses;
    }
  }
  return true;
}

bool RuntimeFace::Draw(FT_Face font, draw::GlyphStore& store, Work& work) noexcept {
  if (!font || !plan_ || FT_Set_Pixel_Sizes(font, 0, Size()) != 0) {
    return false;
  }
  GlyphWork glyph;
  Picture picture;
  work.buffers.Bind(glyph, picture);
  for (std::uint32_t i = 0; i < count_; ++i) {
    if (!needed_[i] || !pictures_[i].empty()) {
      continue;
    }
    draw::Glyph expected;
    if (DrawGlyph(font, plan_->FontGlyph(indices_[i]), true, picture, glyph) != DrawStatus::kDrawn ||
        !image_.FaceAt(0).GlyphAt(i, expected) || Head(expected) != Head(picture)) {
      return false;
    }
    const auto status = store.Put(Key(i), Head(picture), picture.bytes);
    if ((status != draw::GlyphStoreStatus::kOk && status != draw::GlyphStoreStatus::kAside) || !Find(i, store)) {
      return false;
    }
    ++drawn;
  }
  return true;
}

bool RuntimeSizes::Measure(FT_Face font, const draw::FacePlan& plan, RuntimeFace::Work& work,
                           std::span<std::uint8_t> storage, std::span<const std::uint16_t> pixels) noexcept {
  if (faces_.empty() || pixels.size() != faces_.size()) {
    return false;
  }
  for (std::size_t i = 0; i < faces_.size(); ++i) {
    if (!faces_[i].Measure(font, plan, work, storage, pixels[i])) {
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
      return static_cast<std::uint32_t>(slot * kTrialGlyphs + *index);
    }
  }
  return std::nullopt;
}

RuntimeSizes::Counts RuntimeSizes::Totals() const noexcept {
  Counts counts;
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

bool RuntimeSizes::Draw(FT_Face font, draw::GlyphStore& store, RuntimeFace::Work& work) noexcept {
  for (auto& face : faces_) {
    if (face.misses != 0 && !face.Draw(font, store, work)) {
      return false;
    }
  }
  return true;
}

bool RuntimeSizes::Request(std::uint32_t handle, draw::GlyphStore& store) noexcept {
  const auto slot = handle / kTrialGlyphs;
  return slot < faces_.size() && faces_[slot].Request(handle % kTrialGlyphs, store);
}

std::span<const std::uint8_t> RuntimeSizes::PictureAt(std::uint32_t handle) const noexcept {
  const auto slot = handle / kTrialGlyphs;
  return slot < faces_.size() ? faces_[slot].PictureAt(handle % kTrialGlyphs) : std::span<const std::uint8_t>{};
}

}  // namespace bn::font_tool
