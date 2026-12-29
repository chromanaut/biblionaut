#include "font/runtime_face.h"

#include <algorithm>
#include <cstring>

#include "core/arena.h"
#include "core/checksum.h"
#include "core/endian.h"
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

bool RuntimeSelection::Select(const draw::FacePlan& plan, std::string_view sample, draw::FaceRole role,
                              const RuntimeSelection* previous) noexcept {
  if (plan_ || !plan.IsBound() || role > draw::FaceRole::kMono) {
    return false;
  }
  core::StaticArena<kCapacity * sizeof(std::uint32_t)> scratch;
  if (previous && previous->plan_ && (previous->plan_ != &plan || previous->role_ != role)) {
    return false;
  }
  const auto prefix = previous ? previous->Indices() : std::span<const std::uint32_t>{};
  const auto selected = SelectParagraph(plan, scratch, prefix, kCapacity, sample, previous != nullptr);
  if (selected.empty()) {
    return false;
  }
  std::ranges::copy(selected, indices_.begin());
  plan_ = &plan;
  count_ = static_cast<std::uint8_t>(selected.size());
  role_ = role;
  return true;
}

bool RuntimeSelection::Covers(std::string_view text) const noexcept {
  const auto selected = [this](std::uint32_t index) { return std::ranges::contains(Indices(), index); };
  return plan_ != nullptr && !text.empty() && CollectParagraph(*plan_, text, selected, true);
}

std::uint32_t RuntimeSelection::SeedChecksum(std::span<const std::uint8_t> tables) const noexcept {
  std::array<std::uint8_t, 4> bytes{};
  core::StoreLe32(bytes, 0, SizeMetrics::kRules);
  auto sum = core::Crc32(bytes, Plan().ImageChecksum());
  for (const auto index : Indices()) {
    core::StoreLe32(bytes, 0, index);
    sum = core::Crc32(bytes, sum);
  }
  return core::Crc32(tables, sum);
}

bool RuntimeFace::Seed(const RuntimeSelection& selection, std::uint16_t pixels,
                       std::span<const std::uint8_t> seed) noexcept {
  if (selection_ || selection.Indices().empty() || pixels == 0 || seed.size() <= 4 || seed.size() > kMaxSeedBytes) {
    return false;
  }
  const auto tables = seed.first(seed.size() - 4);
  if (core::LoadLe32(seed, tables.size()) != selection.SeedChecksum(tables) ||
      image_.Open(tables) != draw::FontStatus::kOk) {
    return false;
  }
  const auto face = image_.FaceAt(0);
  if (image_.Faces() != 1 || face.Role() != selection.Role() || face.Style() != 0 || face.Size() != pixels ||
      face.Glyphs() != selection.Indices().size()) {
    image_.Close();
    return false;
  }
  selection_ = &selection;
  tables_ = tables;
  return true;
}

bool RuntimeFace::Measure(FT_Face font, const RuntimeSelection& selection, Work& work, std::span<std::uint8_t> storage,
                          std::uint16_t pixels, ParagraphTimes* times) noexcept {
  if (!font || pixels == 0 || selection.Indices().empty() || selection_) {
    return false;
  }
  core::Arena scratch(work.scratch.data(), work.scratch.size());
  GlyphWork glyph;
  Picture picture;
  work.buffers.Bind(glyph, picture);
  FaceFile file;
  file.role = selection.Role();
  font_tool::ParagraphFace face{selection.Indices(), {}, {}, storage};
  if (MeasureParagraph(font, file, selection.Plan(), pixels, scratch, glyph, face, times) !=
          SizeMetrics::Preparation::kReady ||
      image_.Open(face.tables) != draw::FontStatus::kOk) {
    return false;
  }
  selection_ = &selection;
  tables_ = face.tables;
  return true;
}

draw::Face RuntimeFace::For(std::string_view text, std::uint16_t pixels) const noexcept {
  if (!selection_ || pixels != Size() || !selection_->Covers(text)) {
    return {};
  }
  return image_.FaceAt(0);
}

std::optional<std::uint32_t> RuntimeFace::Handle(const draw::Glyph& glyph) const noexcept {
  // The runtime tables and their shared blank picture stay in memory
  // while the viewer runs. Only this image owns that picture.
  draw::Glyph local;
  if (glyph.picture.empty() || glyph.index >= Count() || !image_.FaceAt(0).GlyphAt(glyph.index, local) ||
      local.picture.data() != glyph.picture.data()) {
    return std::nullopt;
  }
  return glyph.index;
}

draw::GlyphKey RuntimeFace::Key(std::size_t index) const noexcept {
  return {.font = selection_->Plan().Checksum(),
          .glyph = selection_->FontGlyph(index),
          .size = Size(),
          .rules = SizeMetrics::kRules};
}

void RuntimeFace::Reset() noexcept {
  Begin();
  image_.Close();
  selection_ = nullptr;
  tables_ = {};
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
  if (index == 0 || index >= Count() || selection_->FontGlyph(index) == 0) {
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
  if (!font || !selection_ || FT_Set_Pixel_Sizes(font, 0, Size()) != 0) {
    return false;
  }
  GlyphWork glyph;
  Picture picture;
  work.buffers.Bind(glyph, picture);
  for (std::uint32_t i = 0; i < Count(); ++i) {
    if (!needed_[i] || !pictures_[i].empty()) {
      continue;
    }
    draw::Glyph expected;
    if (DrawGlyph(font, selection_->FontGlyph(i), true, picture, glyph) != DrawStatus::kDrawn ||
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

bool RuntimeSizes::Measure(FT_Face font, const RuntimeSelection& selection, RuntimeFace::Work& work,
                           std::span<std::uint8_t> storage, std::span<const std::uint16_t> pixels,
                           ParagraphTimes* times) noexcept {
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

bool RuntimeFace::Extend(FT_Face font, RuntimeSelection& selection, const RuntimeSelection& next, std::uint16_t pixels,
                         Work& work, std::span<std::uint8_t> storage) noexcept {
  if (!font || pixels == 0 || next.Indices().size() <= selection.Indices().size() ||
      !std::ranges::equal(next.Indices().first(selection.Indices().size()), selection.Indices()) ||
      (selection_ && (selection_ != &selection || &selection.Plan() != &next.Plan() ||
                      selection.Role() != next.Role() || Size() != pixels || storage.data() != tables_.data())) ||
      (!selection_ && !selection.Indices().empty())) {
    return false;
  }
  // MeasureParagraph assumes an unchanged size means the same open file.
  if (selection_ && FT_Set_Pixel_Sizes(font, 0, pixels) != 0) {
    return false;
  }
  core::Arena scratch(work.scratch.data(), work.scratch.size());
  GlyphWork glyph;
  Picture picture;
  work.buffers.Bind(glyph, picture);
  FaceFile file;
  file.role = next.Role();
  font_tool::ParagraphFace face{next.Indices(), image_.FaceAt(0), selection.Indices(), storage};
  if (MeasureParagraph(font, file, next.Plan(), pixels, scratch, glyph, face) != SizeMetrics::Preparation::kReady ||
      image_.Open(face.tables) != draw::FontStatus::kOk) {
    return false;
  }
  selection = next;
  selection_ = &selection;
  tables_ = face.tables;
  return true;
}

layout::BodyRange RunFaces::BodySizes(draw::FamilyId family) const noexcept {
  if (family.number == 0 && (family.kind == draw::FaceRole::kSerif || family.kind == draw::FaceRole::kSans)) {
    return {22, 38};
  }
  return {};
}

draw::LineMetrics RunFaces::Metrics(draw::FaceRole role, std::uint16_t pixels) noexcept {
  if (role > draw::FaceRole::kMono || pixels < draw::BuiltinFace::kFirstSize || pixels > draw::BuiltinFace::kLastSize) {
    return {};
  }
  const auto* file = worker_.FileFor(role);
  return file ? file->Metrics(pixels) : draw::LineMetrics{};
}

std::optional<std::uint32_t> RunFaces::Handle(const draw::Glyph& glyph) noexcept {
  const auto handle = RuntimeSizes(faces_).Handle(glyph);
  if (handle) {
    pinned_[*handle / kTrialGlyphs] = true;
  }
  return handle;
}

draw::Face RunFaces::ForRun(draw::FaceRole role, std::uint16_t pixels, std::string_view text) noexcept {
  if (role > draw::FaceRole::kMono || pixels < draw::BuiltinFace::kFirstSize || pixels > draw::BuiltinFace::kLastSize ||
      text.find_first_not_of(' ') == std::string_view::npos || std::ranges::any_of(text, [](char c) {
        return static_cast<unsigned char>(c) < 32U || static_cast<unsigned char>(c) > 126U;
      })) {
    return {};
  }
  std::size_t match = kSlots;
  std::size_t spare = kSlots;
  for (std::size_t i = 0; i < kSlots; ++i) {
    if (faces_[i].Size() == pixels && RoleAt(i) == role) {
      if (const auto ready = faces_[i].For(text, pixels); ready.Valid()) {
        used_[i] = ++clock_;
        return ready;
      }
      match = i;
    }
    if (!pinned_[i] && (spare == kSlots || used_[i] < used_[spare])) {
      spare = i;
    }
  }
  const auto* file = worker_.FileFor(role);
  if (!file) {
    return {};
  }
  RuntimeSelection next;
  const bool extend = match != kSlots && next.Select(file->Plan(), text, role, &selections_[match]);
  const auto slot = extend ? match : spare;
  if (slot == kSlots) {
    return {};
  }
  auto& face = faces_[slot];
  if (!extend) {
    // A later page can replace a full selection even at the same size.
    const RuntimeSelection empty;
    if (!next.Select(file->Plan(), text, role, &empty)) {
      return {};
    }
    face.Reset();
    selections_[slot] = {};
    used_[slot] = 0;
  }
  const auto bytes = storage_.size() / kSlots;
  if (!worker_.Extend(face, selections_[slot], next, pixels, storage_.subspan(slot * bytes, bytes))) {
    return {};
  }
  used_[slot] = ++clock_;
  return face.For(text, pixels);
}

layout::BodyRange DemandSizes::BodySizes(draw::FamilyId family) const noexcept {
  if (adjustable_ && family == draw::FamilyId{draw::FaceRole::kSerif, 0}) {
    return {22, 38};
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
  // Requests describe the page just resolved. Layout may have measured
  // other sizes for a previous page or for text beyond the page break.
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
  if (tables.empty() || tables.size() > ReaderMeasure::kTableBytes || out.size() < tables.size() + 4) {
    return 0;
  }
  std::ranges::copy(tables, out.begin());
  core::StoreLe32(out, tables.size(), selection_.SeedChecksum(tables));
  return tables.size() + 4;
}

bool DemandSizes::RestorePageSeed(std::span<const std::uint8_t> seed) noexcept {
  if (seed.size() <= 4 || seed.size() > RuntimeFace::kMaxSeedBytes || seed.size() > storage_.size() ||
      std::ranges::contains(attempted_, true)) {
    return false;
  }
  const auto resident = storage_.first(seed.size());
  if (resident.data() != seed.data()) {
    std::memmove(resident.data(), seed.data(), seed.size());
  }
  for (const auto pixels : pixels_) {
    if (Seed(pixels, resident)) {
      // The checksum is no longer needed. The next size may overwrite it.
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
      // The drawer must see the same fallback as the pager, even if
      // the decoder becomes available between the two calls.
      attempted_[i] = true;
      worker_.MeasureSize(face, pixels, storage_.subspan(used_));
      used_ += face.Tables().size();
    }
    return face.For(text, pixels);
  }
  return {};
}

}  // namespace bn::font_tool
