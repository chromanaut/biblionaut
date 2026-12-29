#include "font/runtime_face.h"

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

bool RuntimeFace::Measure(FT_Face font, const draw::FacePlan& plan, Work& work) noexcept {
  if (!font || !plan.IsBound() || count_ != 0) {
    return false;
  }
  core::Arena scratch(work.scratch.data(), work.scratch.size());
  const auto selected = SelectParagraph(plan, scratch, {}, kTrialGlyphs, kRuntimeSample);
  if (selected.empty()) {
    return false;
  }
  GlyphWork glyph;
  Picture picture;
  work.buffers.Bind(glyph, picture);
  FaceFile file;
  file.role = draw::FaceRole::kSerif;
  ParagraphFace face{selected, {}, {}, tables_};
  if (MeasureParagraph(font, file, plan, kRuntimeSize, scratch, glyph, face) != SizeMetrics::Preparation::kReady ||
      image_.Open(face.tables) != draw::FontStatus::kOk) {
    return false;
  }
  for (std::size_t i = 0; i < selected.size(); ++i) {
    numbers_[i] = plan.FontGlyph(selected[i]);
  }
  checksum_ = plan.Checksum();
  count_ = selected.size();
  length_ = face.tables.size();
  return true;
}

draw::GlyphKey RuntimeFace::Key(std::size_t index) const noexcept {
  return {.font = checksum_, .glyph = numbers_[index], .size = kRuntimeSize, .rules = SizeMetrics::kRules};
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
  if (index == 0 || index >= count_ || numbers_[index] == 0) {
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
  if (!font || FT_Set_Pixel_Sizes(font, 0, kRuntimeSize) != 0) {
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
    if (DrawGlyph(font, numbers_[i], true, picture, glyph) != DrawStatus::kDrawn ||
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

}  // namespace bn::font_tool
