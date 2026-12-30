#include "font/runtime_face.h"

#include <algorithm>
#include <cstring>
#include <new>

#include "core/arena.h"
#include "core/checksum.h"
#include "core/endian.h"
#include "core/text.h"
#include "core/utf8.h"
#include "font/face_plan.h"
#include "font/glyph.h"
#include "font/metric_cache.h"
#include "font/paragraph_selection.h"
#include "font/preset.h"
#include "font/size_metrics.h"

namespace bn::font_tool {
namespace {
// Stay within the built-in fonts' Latin hinter tables. A new script
// can require more memory than the X4 worker has. The plan must still
// cover each visible character, including any requested substitution.
bool ProseText(std::string_view text) noexcept {
  for (std::size_t at = 0; at < text.size();) {
    const auto byte = static_cast<std::uint8_t>(text[at]);
    if (byte >= 0x20 && byte <= 0x7E) {
      ++at;
      continue;
    }
    const auto ch = core::CharacterAt(text, at);
    const auto c = ch.codePoint;
    // Latin-1 through Extended-B and the additional precomposed letters.
    // Omit the ordinals and superscripts that use other hinter tables.
    const bool latin = (c >= 0xA0 && c <= 0xA9) || (c >= 0xAB && c <= 0xB1) || (c >= 0xB4 && c <= 0xB8) ||
                       (c >= 0xBB && c <= 0x24F) || (c >= 0x1E00 && c <= 0x1EFF);
    const bool punctuation =
        (c >= 0x2000 && c <= 0x200A) || (c >= 0x2010 && c <= 0x2027) || (c >= 0x202F && c <= 0x203A) || c == 0x20AC;
    if (!ch.good || (!latin && !punctuation && c != 0x2060 && c != 0xFEFF)) {
      return false;
    }
    at += ch.bytes;
  }
  return true;
}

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
                              const RuntimeSelection* previous, std::size_t limit, draw::LetterForms forms) noexcept {
  if (plan_ || !plan.IsBound() || role > draw::FaceRole::kMono) {
    return false;
  }
  core::StaticArena<kTrialGlyphs * sizeof(std::uint32_t)> scratch;
  if (previous && previous->plan_ && (previous->plan_ != &plan || previous->role_ != role)) {
    return false;
  }
  const auto prefix = previous ? previous->Indices() : std::span<const std::uint32_t>{};
  const auto selected = SelectParagraph(plan, scratch, prefix, std::min(limit, previous ? kTrialGlyphs : kCapacity),
                                        sample, previous != nullptr, forms);
  if (selected.empty()) {
    return false;
  }
  std::ranges::copy(selected, indices_.begin());
  plan_ = &plan;
  count_ = static_cast<std::uint8_t>(selected.size());
  role_ = role;
  return true;
}

bool RuntimeSelection::Covers(std::string_view text, draw::LetterForms forms) const noexcept {
  const auto selected = [this](std::uint32_t index) { return std::ranges::contains(Indices(), index); };
  return plan_ != nullptr && !text.empty() && CollectParagraph(*plan_, text, selected, true, forms);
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
  return ForRun(text, pixels, {});
}

draw::Face RuntimeFace::ForRun(std::string_view text, std::uint16_t pixels, draw::LetterForms forms) const noexcept {
  if (!selection_ || pixels != Size() || !selection_->Covers(text, forms)) {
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
  needed_.reset();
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
  if (index == 0 || index >= Count() || index >= kCapacity || selection_->FontGlyph(index) == 0) {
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
  if (!font || !selection_ || Count() > kCapacity || FT_Set_Pixel_Sizes(font, 0, Size()) != 0) {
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

SizeMetrics::Preparation RuntimeFace::Update::Apply(FT_Face font, Work& work, MetricCache* cache,
                                                    draw::LineMetrics lines) const noexcept {
  using Preparation = SizeMetrics::Preparation;
  const bool extend = coverage == SizeMetrics::Coverage::kExtend;
  if (pixels == 0 || next.Indices().empty()) {
    return Preparation::kFailed;
  }
  // Even a replacement can borrow measurements by full plan index.
  // Local indices need not match, but the file, style and size must.
  const bool reuse = target.selection_ == &selection && &selection.Plan() == &next.Plan() &&
                     selection.Role() == next.Role() && target.Size() == pixels &&
                     tables.data() == target.tables_.data();
  const auto previous = reuse ? selection.Indices() : std::span<const std::uint32_t>{};
  if (extend && (!reuse || next.Indices().size() <= previous.size() ||
                 !std::ranges::equal(next.Indices().first(previous.size()), previous))) {
    return Preparation::kFailed;
  }
  // MeasureParagraph assumes an unchanged size means the same open file.
  if (font && reuse && FT_Set_Pixel_Sizes(font, 0, pixels) != 0) {
    return Preparation::kFailed;
  }
  core::Arena scratch(work.scratch.data(), work.scratch.size());
  GlyphWork glyph;
  Picture picture;
  work.buffers.Bind(glyph, picture);
  FaceFile file;
  file.role = next.Role();
  font_tool::ParagraphFace face{next.Indices(), reuse ? target.image_.FaceAt(0) : draw::Face{}, previous, tables};
  face.cache = cache;
  face.lines = lines;
  const auto result = MeasureParagraph(font, file, next.Plan(), pixels, scratch, glyph, face);
  if (result != Preparation::kReady) {
    return result;
  }
  if (target.image_.Open(face.tables) != draw::FontStatus::kOk) {
    target.Reset();
    selection = {};
    return Preparation::kFailed;
  }
  selection = next;
  target.selection_ = &selection;
  target.tables_ = face.tables;
  return Preparation::kReady;
}

void RunFaces::Configure(std::size_t heapPsramBytes) noexcept {
  if (extra_ || clock_ != 0) {
    return;
  }
  // Keep all of a profile or none of it. Try smaller blocks if
  // fragmentation prevents a large contiguous allocation.
  heapPsramBytes = std::min(heapPsramBytes, FontBudget::kLargestProfile);
  for (auto budget = FontBudget::ForPsram(heapPsramBytes); budget.metricSlots > kSlots;
       budget = FontBudget::ForPsram(heapPsramBytes /= 2)) {
    std::unique_ptr<Expanded> memory(new (std::nothrow) Expanded);
    if (!memory) {
      return;
    }
    constexpr std::size_t kSlotBytes = 4096;
    const auto bytes = budget.metricSlots * kSlotBytes;
    memory->budget = budget;
    memory->pictures.reset(new (std::nothrow) std::uint8_t[budget.pictureBytes]);
    if (!memory->pictures) {
      continue;
    }
    memory->tables.reset(new (std::nothrow) std::uint8_t[bytes]);
    memory->faces.reset(new (std::nothrow) RuntimeFace[budget.metricSlots]);
    memory->slots.reset(new (std::nothrow) Slot[budget.metricSlots]);
    if (memory->slots && memory->tables && memory->faces) {
      faces_ = {memory->faces.get(), budget.metricSlots};
      storage_ = {memory->tables.get(), bytes};
      extra_ = std::move(memory);
      return;
    }
  }
}

void RunFaces::BindPage(PageGlyphs& page, std::span<std::uint8_t> fallback, PageGlyphs::Retention retention) noexcept {
  const auto budget = Budget();
  const auto buffer = extra_ ? std::span(extra_->pictures.get(), budget.pictureBytes) : fallback;
  page.Bind(buffer, retention, budget);
}

layout::BodyRange RunFaces::BodySizes(draw::FamilyId family) const noexcept {
  if (family.number == 0 && (family.kind == draw::FaceRole::kSerif || family.kind == draw::FaceRole::kSans)) {
    return kRuntimeBodySizes;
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

void PageGlyphs::Bind(std::span<std::uint8_t> storage, Retention retention, FontBudget budget) noexcept {
  *this = {};
  if (budget.pageHandles == 0 || budget.pageHandles > budget.residents || storage.size() < budget.pictureBytes) {
    return;
  }
  storage = storage.first(budget.pictureBytes);
  core::Arena arena(storage.data(), storage.size());
  const auto handles = arena.AllocateArray<GlyphCache::Index>(budget.pageHandles);
  if (!handles.empty() && cache_.Bind(storage.subspan(arena.Used()), budget.residents)) {
    handles_ = handles;
    retention_ = retention;
  }
}

void PageGlyphs::Clear() noexcept {
  const bool retain = retention_ == Retention::kAcrossPages;
  const auto extra = ExtraHandles();
  if (retain && preferredSize_ != 0 && (extra != 0 || spillBytes_ != 0)) {
    cache_.RetireCrowded(handles_.first(count_ - extra), extra, preferredRole_, preferredSize_);
  } else {
    for (std::size_t i = 0; i < count_; ++i) {
      cache_.Release(Slot(i), retain);
    }
  }
  cache_.extra_ = nullptr;
  preferredSize_ = 0;
  handleBytes_ = 0;
  spillBytes_ = 0;
  spare_ = nullptr;
  count_ = 0;
  pending_ = 0;
  ramCount_ = 0;
  reused_ = 0;
  totals_ = {};
}

void PageGlyphs::Retain() noexcept {
  if (retention_ == Retention::kAcrossPages) {
    for (const auto slot : handles_.first(count_ - ExtraHandles())) {
      auto& entry = cache_.At(slot);
      // If RAM fills, the panel can still read this mapped picture.
      if (entry.needed && !entry.ram && !entry.borrowed && !entry.Picture().empty() &&
          cache_.Copy(entry, entry.Picture())) {
        ++ramCount_;
      }
    }
  }
}

std::uint32_t PageGlyphs::Keep(draw::FaceRole role, std::uint32_t font, std::uint16_t pixels, std::uint32_t glyph,
                               const draw::Glyph& measured, draw::PageInk* spare) noexcept {
  if (glyph == 0) {
    return UINT32_MAX;
  }
  const auto next = count_ < handles_.size() ? count_ : GlyphCache::kNone;
  const GlyphCache::Entry key{.head = Head(measured), .font = font, .glyph = glyph, .pixels = pixels, .role = role};
  const auto slot = cache_.Pin(key, next);
  if (slot == GlyphCache::kNone) {
    if (!spare || !Bound() || count_ < handles_.size()) {
      return UINT32_MAX;
    }
    const auto before = spare->Used();
    const auto extra = cache_.PinExtra(key, count_, count_ - handles_.size(), *spare);
    handleBytes_ += spare->Used() - before;
    if (extra == GlyphCache::kNone) {
      return UINT32_MAX;
    }
    if (cache_.At(extra).reused) {
      ++ramCount_;
    }
    return count_++;
  }
  const auto& entry = cache_.At(slot);
  if (entry.handle == count_) {
    handles_[count_++] = slot;
    if (entry.reused) {
      ++ramCount_;
    }
  }
  return entry.handle;
}

void PageGlyphs::Begin(draw::PageInk* spare) noexcept {
  preferredSize_ = 0;
  spare_ = spare;
  totals_ = {};
  reused_ = 0;
  for (std::size_t i = 0; i < count_; ++i) {
    At(i).needed = false;
  }
}

bool PageGlyphs::Request(std::uint32_t handle) noexcept {
  if (handle >= count_) {
    return false;
  }
  At(handle).needed = true;
  return true;
}

std::span<const std::uint8_t> PageGlyphs::PictureAt(std::uint32_t handle) const noexcept {
  return handle < count_ ? At(handle).Picture() : std::span<const std::uint8_t>{};
}

void PageGlyphs::Find(draw::GlyphStore& store) noexcept {
  for (std::size_t i = 0; i < count_; ++i) {
    auto& entry = At(i);
    if (entry.needed) {
      if (!entry.Picture().empty() || entry.Find(store)) {
        if (entry.reused) {
          ++reused_;
        }
        ++totals_.hits;
      } else {
        ++totals_.misses;
      }
    }
  }
}

bool PageGlyphs::NeedsDraw(draw::FaceRole role) const noexcept {
  for (std::size_t i = 0; i < count_; ++i) {
    const auto& entry = At(i);
    if (entry.needed && entry.role == role && entry.Picture().empty()) {
      return true;
    }
  }
  return false;
}

// Use the same fallback for SD hits and freshly drawn ink. Borrowed
// pictures stay pinned for this page but never enter the retirement list.
bool PageGlyphs::Copy(GlyphCache::Entry& entry, std::span<const std::uint8_t> ink) noexcept {
  if (cache_.Copy(entry, ink)) {
    return true;
  }
  if (!spare_ || ink.empty() || ink.size() > UINT16_MAX) {
    return false;
  }
  const auto bytes = spare_->Take(ink.size());
  if (bytes.empty()) {
    return false;
  }
  std::ranges::copy(ink, bytes.begin());
  entry.data = bytes.data();
  entry.length = static_cast<std::uint16_t>(bytes.size());
  entry.borrowed = true;
  spillBytes_ += bytes.size();
  return true;
}

bool PageGlyphs::Supply(const draw::GlyphKey& key, draw::FaceRole role, const draw::StoredGlyph& glyph) noexcept {
  const auto slot =
      cache_.Lookup({.head = glyph.Head(), .font = key.font, .glyph = key.glyph, .pixels = key.size, .role = role});
  if (slot == GlyphCache::kNone) {
    return false;
  }
  auto& entry = cache_.At(slot);
  if (!entry.needed || !entry.Picture().empty() || entry.Key() != key || !Copy(entry, glyph.picture)) {
    return false;
  }
  ++ramCount_;
  ++totals_.hits;
  --totals_.misses;
  return true;
}

bool PageGlyphs::Draw(FT_Face font, draw::FaceRole role, const draw::FacePlan& plan, draw::GlyphStore& store,
                      RuntimeFace::Work& work) noexcept {
  GlyphWork glyph;
  Picture picture;
  work.buffers.Bind(glyph, picture);
  bool complete = true;
  std::uint16_t pixels = 0;
  for (std::size_t i = 0; i < count_; ++i) {
    auto& entry = At(i);
    if (!entry.needed || entry.role != role || !entry.Picture().empty()) {
      continue;
    }
    if (entry.font != plan.Checksum()) {
      return false;
    }
    if (entry.pixels != pixels) {
      if (!font || FT_Set_Pixel_Sizes(font, 0, entry.pixels) != 0) {
        return false;
      }
      pixels = entry.pixels;
    }
    if (DrawGlyph(font, entry.glyph, true, picture, glyph) != DrawStatus::kDrawn || Head(picture) != entry.head) {
      return false;
    }
    ++totals_.drawn;
    const auto status = store.Put(entry.Key(), entry.head, picture.bytes);
    if ((status == draw::GlyphStoreStatus::kOk || status == draw::GlyphStoreStatus::kAside) && entry.Find(store)) {
      continue;
    }
    // The store can be closed, full or contain a mismatched record.
    // Never erase a group that can still back a placed glyph.
    if (!Copy(entry, picture.bytes)) {
      // A smaller glyph later on the page may still fit.
      complete = false;
      continue;
    }
    entry.pending = true;
    ++pending_;
    ++ramCount_;
  }
  return complete;
}

std::optional<std::uint32_t> RunFaces::Handle(const draw::Glyph& glyph, PageGlyphs& page,
                                              draw::PageInk* spare) const noexcept {
  for (std::size_t i = 0; i < faces_.size(); ++i) {
    if (const auto index = faces_[i].Handle(glyph)) {
      return page.Keep(RoleAt(i), Info(i).selection.Plan().Checksum(), faces_[i].Size(),
                       Info(i).selection.FontGlyph(*index), glyph, spare);
    }
  }
  return std::nullopt;
}

bool RunFaces::Resolve(PageGlyphs& page, draw::GlyphStore& store) noexcept {
  page.Find(store);
  if (page.Totals().misses != 0) {
    worker_.Load(page);
  }
  bool complete = true;
  for (const auto role : {draw::FaceRole::kSerif, draw::FaceRole::kSans, draw::FaceRole::kMono}) {
    if (!page.NeedsDraw(role)) {
      continue;
    }
    const auto* file = worker_.FileFor(role);
    if (!file || !worker_.Draw(page, role, file->Plan())) {
      complete = false;
    }
  }
  page.Retain();
  return complete;
}

bool MetricBatch::Collect(const draw::FacePlan& plan, std::uint16_t pixels, std::string_view text,
                          const MetricCache& cache, draw::LetterForms forms) noexcept {
  count_ = 0;
  if (!cache.Ready() || !plan.IsBound() || pixels == 0 || pixels > UINT8_MAX || text.empty()) {
    return false;
  }
  pixels_ = pixels;
  checksum_ = plan.Checksum();
  const auto add = [&](std::uint32_t index) {
    const auto glyph = plan.FontGlyph(index);
    GlyphMetrics metrics{};
    if (std::ranges::contains(std::span(glyphs_).first(count_), glyph) ||
        cache.Find(checksum_, glyph, pixels_, metrics)) {
      return true;
    }
    if (glyph > UINT16_MAX || count_ == glyphs_.size()) {
      return false;
    }
    glyphs_[count_++] = static_cast<std::uint16_t>(glyph);
    return true;
  };
  // A preview may cross words that will use the installed face.
  // Gather the remaining words in one batch. Roll back a partial word
  // if its plan lacks a character or a requested form.
  while (!text.empty()) {
    const auto word = core::First(text, text.find(' '));
    if (!word.empty() && ProseText(word)) {
      const auto before = count_;
      if (!CollectParagraph(plan, word, add, true, forms)) {
        count_ = before;
      }
    }
    text = core::After(text, word.size() + 1);
  }
  return count_ != 0;
}

bool MetricBatch::Measure(FT_Face font, RuntimeFace::Work& work, MetricCache& cache) const noexcept {
  if (!font || !cache.Ready() || count_ == 0 || FT_Set_Pixel_Sizes(font, 0, pixels_) != 0) {
    return false;
  }
  GlyphWork glyph;
  Picture picture;
  work.buffers.Bind(glyph, picture);
  for (const auto id : std::span(glyphs_).first(count_)) {
    if (MeasureGlyph(font, id, true, picture, glyph) != DrawStatus::kDrawn) {
      return false;
    }
    cache.Remember(checksum_, id, pixels_,
                   {picture.advance, picture.width, picture.height, picture.left, picture.top, picture.leftMoved,
                    picture.rightMoved});
  }
  return true;
}

void RunFaces::Prefetch(draw::FaceRole role, std::uint16_t pixels, std::string_view text,
                        draw::LetterForms forms) noexcept {
  Prepare(role, pixels, text, forms, true);
}

draw::Face RunFaces::ForRun(draw::FaceRole role, std::uint16_t pixels, std::string_view text,
                            draw::LetterForms forms) noexcept {
  return Prepare(role, pixels, text, forms, false);
}

draw::Face RunFaces::Prepare(draw::FaceRole role, std::uint16_t pixels, std::string_view text, draw::LetterForms forms,
                             bool preview) noexcept {
  using Preparation = SizeMetrics::Preparation;
  using Coverage = SizeMetrics::Coverage;
  const auto decline = [&](Fallback why) {
    if (!preview) {
      worker_.Declined(why);
    }
    return draw::Face{};
  };
  if (role > draw::FaceRole::kMono) {
    return decline(Fallback::kRole);
  }
  if (pixels < draw::BuiltinFace::kFirstSize || pixels > draw::BuiltinFace::kLastSize) {
    return decline(Fallback::kSize);
  }
  if (text.find_first_not_of(' ') == std::string_view::npos) {
    return decline(Fallback::kEmpty);
  }
  if (!ProseText(text)) {
    // Only a preview may skip words. A real stretch must use one face
    // from start to finish for both line breaking and drawing.
    if (preview && text.contains(' ')) {
      if (const auto* file = worker_.FileFor(role)) {
        worker_.Prefetch(file->Plan(), role, pixels, text, forms);
      }
    }
    return decline(Fallback::kCharacter);
  }
  std::size_t match = faces_.size();
  std::size_t matches = 0;
  std::size_t spare = faces_.size();
  for (std::size_t i = 0; i < faces_.size(); ++i) {
    if (faces_[i].Size() == pixels && RoleAt(i) == role) {
      if (const auto ready = faces_[i].ForRun(text, pixels, forms); ready.Valid()) {
        Info(i).used = ++clock_;
        return ready;
      }
      ++matches;
      // Several slots can hold different subsets at the same size.
      // Look for a complete hit before growing the smallest subset.
      if (match == faces_.size() || faces_[i].Count() < faces_[match].Count()) {
        match = i;
      }
    }
    if (spare == faces_.size() || Info(i).used < Info(spare).used) {
      spare = i;
    }
  }
  const auto* file = worker_.FileFor(role);
  if (!file) {
    return decline(Fallback::kFile);
  }
  const auto limit = Budget().selection;
  RuntimeSelection next;
  const auto measure = [&](std::size_t slot, Coverage coverage) {
    const auto bytes = storage_.size() / faces_.size();
    return worker_.Measure(
        {faces_[slot], Info(slot).selection, next, pixels, storage_.subspan(slot * bytes, bytes), coverage});
  };
  const auto use = [&](std::size_t slot) {
    Info(slot).used = ++clock_;
    return faces_[slot].ForRun(text, pixels, forms);
  };
  if (match != faces_.size() && next.Select(file->Plan(), text, role, &Info(match).selection, limit, forms)) {
    const auto result = measure(match, Coverage::kExtend);
    if (result == Preparation::kReady) {
      return use(match);
    }
    if (result != Preparation::kLimit) {
      return decline(Fallback::kWorker);
    }
  }

  // Allow a second complete preview to avoid measuring a new alphabet
  // word by word. With multiple tables, the words may already fit
  // separately. If adding another table would evict one, batch the
  // missing measurements and leave the decision to the actual run.
  if (preview && matches > 1 && Info(spare).used != 0) {
    worker_.Prefetch(file->Plan(), role, pixels, text, forms);
    return {};
  }

  // Entry and table byte limits are independent. On either limit use
  // a free or least recently used slot, even for the same family and
  // size. Earlier placements already have independent picture handles.
  const RuntimeSelection empty;
  next = {};
  if (!next.Select(file->Plan(), text, role, &empty, limit, forms)) {
    if (preview) {
      worker_.Prefetch(file->Plan(), role, pixels, text, forms);
    }
    return decline(Fallback::kSelection);
  }
  const auto result = measure(spare, Coverage::kReplace);
  if (result != Preparation::kReady) {
    return decline(result == Preparation::kLimit ? Fallback::kTables : Fallback::kWorker);
  }
  return use(spare);
}

layout::BodyRange DemandSizes::BodySizes(draw::FamilyId family) const noexcept {
  if (adjustable_ && family == draw::FamilyId{draw::FaceRole::kSerif, 0}) {
    return kRuntimeBodySizes;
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
