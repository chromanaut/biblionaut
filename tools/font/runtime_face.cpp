#include "font/runtime_face.h"

#include <algorithm>
#include <cstring>
#include <new>

#include "core/arena.h"
#include "core/byte_map.h"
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
#include "layout/paragraph_setter.h"

namespace bn::font_tool {
namespace {
// Pinned independently of the partition, in directory order.
constexpr std::array<std::uint32_t, draw::BuiltinFace::kFiles.size()> kChecksums{
    0xAEA5212AU, 0x6C120892U, 0x907FCBA0U, 0xCE296737U, 0x517608F7U, 0x12823D7AU, 0x68273EA8U,
    0x19AF884CU, 0x6F104B2AU, 0x58F33DC5U, 0x754A8EC0U, 0xF754365EU, 0xFE3D4EA8U};

bool MatchesFile(const auto& entry, draw::FaceId id) noexcept {
  if (entry.role != id.family.kind || entry.style != id.style) {
    return false;
  }
  // Symbol files share role and style. Their glyph numbers are local
  // to the file, even when two happen to have the same dimensions.
  if (entry.role != draw::FaceRole::kFallback) {
    return true;
  }
  return id.family.number < draw::BuiltinFace::kSymbols.size() &&
         entry.font == kChecksums[draw::BuiltinFace::kFaces.size() + id.family.number];
}

// The pinned fonts can draw these runs one character at a time. Leave
// combining sequences, direction controls and non-presentation selectors to
// fallback until the layout engine can position and reorder them.
bool SimpleText(std::string_view text) noexcept {
  for (std::size_t at = 0; at < text.size();) {
    const auto byte = static_cast<std::uint8_t>(text[at]);
    if (byte >= 0x20 && byte <= 0x7E) {
      ++at;
      continue;
    }
    const auto ch = core::CharacterAt(text, at);
    const auto c = ch.codePoint;
    const bool mark = (c >= 0x300 && c <= 0x36F) || (c >= 0x483 && c <= 0x489) || (c >= 0x1AB0 && c <= 0x1AFF) ||
                      (c >= 0x1DC0 && c <= 0x1DFF) || (c >= 0x20D0 && c <= 0x20FF) || (c >= 0x2DE0 && c <= 0x2DFF) ||
                      (c >= 0xA66F && c <= 0xA672) || (c >= 0xA674 && c <= 0xA67D) || c == 0xA69E || c == 0xA69F ||
                      (c >= 0xFE00 && c <= 0xFE0D) || (c >= 0xFE20 && c <= 0xFE2F);
    const bool control =
        c < 0xA0 || (c >= 0x200B && c <= 0x200F) || (c >= 0x2028 && c <= 0x202E) || (c >= 0x2061 && c <= 0x206F);
    // The plan reserves private codes for typographic substitutions.
    if (!ch.good || mark || control || (c >= 0xE000 && c <= 0xF8FF)) {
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

bool RuntimeSelection::Select(const draw::FacePlan& plan, std::string_view sample, draw::FaceId id,
                              const RuntimeSelection* previous, std::size_t limit, draw::LetterForms forms) noexcept {
  if (plan_ || !plan.HasTables() || !std::ranges::contains(draw::BuiltinFace::kFiles, id)) {
    return false;
  }
  core::StaticArena<kTrialGlyphs * sizeof(std::uint32_t)> scratch;
  if (previous && previous->plan_ && (previous->plan_ != &plan || previous->id_ != id)) {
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
  id_ = id;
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
  if (image_.Faces() != 1 || face.Role() != selection.Role() || face.Style() != selection.Id().style ||
      face.Size() != pixels || face.Glyphs() != selection.Indices().size()) {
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
  work.buffers.Bind(glyph);
  FaceFile file;
  file.role = selection.Role();
  file.style = selection.Id().style;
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
          .rules = selection_->Plan().HasHintMap() ? SizeMetrics::kRules : SizeMetrics::kUniformRules};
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
  work.BindForDrawing(glyph, picture);
  for (std::uint32_t i = 0; i < Count(); ++i) {
    if (!needed_[i] || !pictures_[i].empty()) {
      continue;
    }
    draw::Glyph expected;
    if (DrawGlyph(font, selection_->FontGlyph(i), (selection_->Id().style & draw::kItalic) == 0, picture, glyph,
                  nullptr, selection_->Plan().LightHint(selection_->FontGlyph(i))) != DrawStatus::kDrawn ||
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
                     selection.Id() == next.Id() && target.Size() == pixels && tables.data() == target.tables_.data();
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
  work.buffers.Bind(glyph);
  FaceFile file;
  file.role = next.Role();
  file.style = next.Id().style;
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

RunFaces::FileResult RunFaces::OpenBuiltin(draw::BuiltinFace& file, core::ByteMap& pack, draw::FaceId id,
                                           draw::BuiltinFace::FileChecks& checks, Access access) noexcept {
  const auto& ids = draw::BuiltinFace::kFiles;
  const auto found = std::ranges::find(ids, id);
  if (found == ids.end()) {
    file.Close();
    return std::unexpected(draw::FontStatus::kBadImage);
  }
  const auto expected = kChecksums[static_cast<std::size_t>(found - ids.begin())];
  const auto status =
      access == Access::kPlan ? file.TryOpenPlan(pack, id, checks, expected) : file.TryOpen(pack, id, &checks);
  if (status != draw::FontStatus::kOk) {
    return std::unexpected(status);
  }
  if (file.Plan().Checksum() != expected || !file.Plan().HasHintMap()) {
    file.Close();
    return std::unexpected(draw::FontStatus::kBadImage);
  }
  return &file;
}

std::uint32_t RunFaces::LayoutChecksum(std::uint32_t image) const noexcept {
  // The file checksums are pinned by OpenBuiltin in directory order.
  // Bump when changing plan generation, substitutions, sizing or fallback
  // without changing the partition version or the measurement rules.
  constexpr std::uint32_t kLayoutRules = 3;
  const auto budget = Budget();
  std::array<std::uint8_t, 16 + 4 * kChecksums.size()> bytes{};
  core::StoreLe32(bytes, 0, draw::BuiltinFace::kMagic);
  core::StoreLe32(bytes, 4, kLayoutRules);
  core::StoreLe16(bytes, 8, SizeMetrics::kRules);
  core::StoreLe16(bytes, 10, budget.selection);
  core::StoreLe16(bytes, 12, budget.metricSlots);
  core::StoreLe16(bytes, 14, static_cast<std::uint16_t>(storage_.size() / faces_.size()));
  for (std::size_t i = 0; i < kChecksums.size(); ++i) {
    core::StoreLe32(bytes, 16 + i * 4, kChecksums[i]);
  }
  return core::Crc32(bytes, image);
}

layout::BodyRange RunFaces::BodySizes(draw::FamilyId family) const noexcept {
  if (family.number == 0 && (family.kind == draw::FaceRole::kSerif || family.kind == draw::FaceRole::kSans)) {
    return kRuntimeBodySizes;
  }
  return {};
}

const draw::BuiltinFace* RunFaces::FileFor(draw::FaceId id) noexcept {
  if (!std::ranges::contains(draw::BuiltinFace::kFiles, id)) {
    return nullptr;
  }
  std::span<Mapping> mappings = mappings_;
  if (extra_) {
    mappings = std::span(extra_->mappings).first(extra_->budget.Plans());
  }
  for (auto& mapping : mappings) {
    if (mapping.file.Plan().HasTables() && mapping.id == id) {
      mapping.used = ++clock_;
      return &mapping.file;
    }
  }
  auto victim = std::ranges::min_element(mappings, {}, &Mapping::used);
  for (;;) {
    // Retire all subsets of this plan before OpenFile reuses its address.
    // Placed handles carry the file checksum and glyph number.
    if (victim->file.Plan().HasTables()) {
      for (std::size_t i = 0; i < faces_.size(); ++i) {
        if (Info(i).selection.Id() == victim->id && faces_[i].Count() != 0) {
          faces_[i].Reset();
          Info(i) = {};
        }
      }
    }
    victim->used = 0;
    const auto opened = worker_.OpenFile(victim->file, id);
    if (opened) {
      victim->id = id;
      victim->used = ++clock_;
      return *opened;
    }
    if (opened.error() != draw::FontStatus::kNoRoom) {
      return nullptr;
    }
    // The next plan may need more pages than the last one.
    // Release another mapping on each retry, never the same one.
    victim = std::ranges::min_element(
        mappings, {}, [](const Mapping& entry) { return entry.file.Plan().HasTables() ? entry.used : UINT32_MAX; });
    if (!victim->file.Plan().HasTables()) {
      return nullptr;
    }
  }
}

draw::LineMetrics RunFaces::Metrics(draw::FaceId id, std::uint16_t pixels) noexcept {
  if (pixels < draw::BuiltinFace::kFirstSize || pixels > draw::BuiltinFace::kLastSize) {
    return {};
  }
  const auto* file = FileFor(id);
  const auto row = file ? file->Metrics(pixels) : draw::LineMetrics{};
  if (row.height == 0) {
    ++unavailable_;
  }
  return row;
}

bool RunFaces::CapitalWork(layout::CapitalJob& job) noexcept {
  const auto* file = FileFor(job.capital.face);
  if (file && worker_.CapitalWork(*file, job)) {
    return true;
  }
  ++unavailable_;
  return false;
}

bool RunFaces::Placeholder(draw::FaceId id, std::uint16_t pixels, draw::Glyph& glyph) noexcept {
  const auto* file = FileFor(id);
  if (!file) {
    ++unavailable_;
    return false;
  }
  MetricCache cache({});
  cache.UseBase(*file);
  GlyphMetrics metrics{};
  if (!cache.Find(file->Plan().Checksum(), 0, pixels, metrics)) {
    ++unavailable_;
    return false;
  }
  glyph.advance = metrics.advance;
  glyph.rightMoved = metrics.rightMoved;
  return true;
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
                               const draw::Glyph& measured, draw::PageInk* spare, std::uint8_t style) noexcept {
  if (glyph == 0) {
    return UINT32_MAX;
  }
  const auto next = count_ < handles_.size() ? count_ : GlyphCache::kNone;
  const GlyphCache::Entry key{.head = Head(measured),
                              .font = font,
                              .glyph = glyph,
                              .pixels = pixels,
                              .role = role,
                              .style = static_cast<std::uint8_t>(style & 3U)};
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

bool PageGlyphs::NeedsDraw(draw::FaceId id) const noexcept {
  for (std::size_t i = 0; i < count_; ++i) {
    const auto& entry = At(i);
    if (entry.needed && MatchesFile(entry, id) && entry.Picture().empty()) {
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
  if (!spare_ || ink.empty() || ink.size() != entry.Length()) {
    return false;
  }
  const auto bytes = spare_->Take(ink.size());
  if (bytes.empty()) {
    return false;
  }
  std::ranges::copy(ink, bytes.begin());
  entry.data = bytes.data();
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

bool PageGlyphs::Draw(FT_Face font, draw::FaceId id, const draw::FacePlan& plan, draw::GlyphStore& store,
                      RuntimeFace::Work& work) noexcept {
  GlyphWork glyph;
  Picture picture;
  work.BindForDrawing(glyph, picture);
  bool complete = true;
  std::uint16_t pixels = 0;
  for (std::size_t i = 0; i < count_; ++i) {
    auto& entry = At(i);
    if (!entry.needed || !MatchesFile(entry, id) || !entry.Picture().empty()) {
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
    if (DrawGlyph(font, entry.glyph, (id.style & draw::kItalic) == 0, picture, glyph, nullptr,
                  plan.LightHint(entry.glyph)) != DrawStatus::kDrawn ||
        Head(picture) != entry.head) {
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
                       Info(i).selection.FontGlyph(*index), glyph, spare, Info(i).selection.Id().style);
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
  for (const auto id : draw::BuiltinFace::kFiles) {
    if (!page.NeedsDraw(id)) {
      continue;
    }
    const auto* file = FileFor(id);
    if (!file || !worker_.Draw(page, id, *file)) {
      complete = false;
    }
  }
  page.Retain();
  return complete;
}

bool MetricBatch::Collect(const draw::FacePlan& plan, std::uint16_t pixels, std::string_view text,
                          const MetricCache& cache, draw::LetterForms forms) noexcept {
  count_ = 0;
  // A preview can use the pack and flash before reading a snapshot.
  // Collect again if the snapshot supplies any more measurements.
  if (!cache.Available() || (!cache.Ready() && !cache.CanProbe()) || !plan.HasTables() || pixels == 0 ||
      pixels > UINT8_MAX || text.empty()) {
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
    if (!word.empty() && SimpleText(word)) {
      const auto before = count_;
      if (!CollectParagraph(plan, word, add, true, forms)) {
        count_ = before;
      }
    }
    text = core::After(text, word.size() + 1);
  }
  return count_ != 0;
}

bool MetricBatch::Measure(FT_Face font, const draw::FacePlan& plan, RuntimeFace::Work& work,
                          MetricCache& cache) const noexcept {
  if (!font || plan.Checksum() != checksum_ || !cache.Ready() || count_ == 0 ||
      FT_Set_Pixel_Sizes(font, 0, pixels_) != 0) {
    return false;
  }
  GlyphWork glyph;
  work.buffers.Bind(glyph);
  Picture picture;
  for (const auto id : std::span(glyphs_).first(count_)) {
    if (MeasureGlyph(font, id, !IsItalic(font), picture, glyph, nullptr, plan.LightHint(id)) != DrawStatus::kDrawn) {
      return false;
    }
    cache.Remember(checksum_, id, pixels_,
                   {picture.advance, picture.width, picture.height, picture.left, picture.top, picture.leftMoved,
                    picture.rightMoved});
  }
  return true;
}

void RunFaces::Prefetch(draw::FaceId id, std::uint16_t pixels, std::string_view text,
                        draw::LetterForms forms) noexcept {
  [[maybe_unused]] const auto preview = Prepare(id, pixels, text, forms, true);
}

draw::Face RunFaces::ForRun(draw::FaceId id, std::uint16_t pixels, std::string_view text, draw::LetterForms forms,
                            draw::Face* fallback) noexcept {
  if (fallback) {
    *fallback = {};
  }
  auto ready = Prepare(id, pixels, text, forms, false);
  if (!ready && ready.error() == Fallback::kSelection && fallback) {
    ready = WithSymbols(id, pixels, text, forms, *fallback);
  }
  if (!ready) {
    // Unsupported characters and selection limits are repeatable. A
    // failed worker or a mapping/table shortage depends on this turn.
    if (ready.error() == Fallback::kWorker || ready.error() == Fallback::kFile || ready.error() == Fallback::kTables) {
      ++unavailable_;
    }
    worker_.Declined(ready.error());
    return {};
  }
  return *ready;
}

RunFaces::Prepared RunFaces::WithSymbols(draw::FaceId id, std::uint16_t pixels, std::string_view text,
                                         draw::LetterForms forms, draw::Face& fallback) noexcept {
  // Try mono first for common arrows and operators. Offer only the
  // missing characters to each candidate. Spaces interrupt ligatures
  // across the other face without changing the original text or offsets.
  constexpr draw::FaceId kMono{{draw::FaceRole::kMono}};
  constexpr auto kLimit = layout::ParagraphSetter::kMaxWordBytes;
  if (id.family.kind == draw::FaceRole::kFallback || text.size() > kLimit) {
    return std::unexpected(Fallback::kSelection);
  }
  const auto* file = FileFor(id);
  if (!file) {
    return std::unexpected(Fallback::kFile);
  }
  std::array<char, kLimit> body{};
  std::array<char, kLimit> symbols{};
  bool missing = false;
  bool symbolRange = true;
  std::uint32_t single = 0;
  for (std::size_t at = 0; at < text.size();) {
    const auto ch = core::CharacterAt(text, at);
    const auto code = forms.Code(ch.codePoint);
    const bool use = layout::FaceMeasure::Drawn(ch.codePoint) && file->Plan().Index(code) == 0;
    if (use && code != ch.codePoint) {
      return std::unexpected(Fallback::kSelection);
    }
    // Preserve mono's coverage of individual letters, but never
    // borrow a shaping script from a mathematical font.
    if (use) {
      single = !missing || single == code ? code : 0;
      symbolRange &= (code >= 0x2000 && code <= 0x2BFF) || (code >= 0x1D400 && code <= 0x1D7FF) ||
                     (code >= 0x1F000 && code <= 0x1FBFF);
    }
    missing |= use;
    std::memcpy((use ? symbols : body).data() + at, text.data() + at, ch.bytes);
    std::memset((use ? body : symbols).data() + at, ' ', ch.bytes);
    at += ch.bytes;
  }
  if (!missing) {
    return std::unexpected(Fallback::kSelection);
  }
  const std::string_view extra(symbols.data(), text.size());
  // Only a single borrowed face can serve one stretch. Never mix
  // partial coverage, or retain a pointer across a mapping change.
  // For a single missing code point the first compatible file is
  // independent of size and body family. Avoid evicting the primary
  // plan just to rediscover the same preceding misses.
  constexpr auto& kSources = draw::BuiltinFace::kSymbols;
  constexpr auto kChoices = static_cast<std::uint32_t>(1 + kSources.size());
  std::uint32_t first = 0;
  if (single != 0) {
    for (const auto entry : symbols_) {
      if (entry / kChoices == single) {
        first = entry % kChoices;
        break;
      }
    }
  }
  auto borrowed = kMono;
  Prepared result = std::unexpected(Fallback::kSelection);
  const std::uint32_t end = symbolRange ? kChoices : 1;
  for (auto index = first; index < end; ++index) {
    borrowed = index == 0 ? kMono : kSources[index - 1];
    if (borrowed == id) {
      continue;
    }
    result = Prepare(borrowed, pixels, extra, {}, false);
    if (result) {
      if (single != 0 && index > first) {
        symbols_[nextSymbol_++ % symbols_.size()] = single * kChoices + index;
      }
      break;
    }
    if (result.error() != Fallback::kSelection) {
      return result;
    }
  }
  if (!result) {
    return result;
  }
  // Even an all-symbol run uses the requested face for its line metrics
  // and hyphen. Every selection already includes the x-height glyph.
  const std::string_view own(body.data(), text.size());
  const auto primary =
      Prepare(id, pixels, own.find_first_not_of(' ') == std::string_view::npos ? "x" : own, forms, false);
  if (!primary) {
    return primary;
  }
  // Preparing the primary can evict a mapping or a measurement table.
  // Reacquire the borrowed fallback without opening or replacing anything.
  for (std::size_t i = 0; i < faces_.size(); ++i) {
    if (Info(i).selection.Id() == borrowed) {
      if (const auto face = faces_[i].ForRun(extra, pixels, {}); face.Valid()) {
        fallback = face;
        return primary;
      }
    }
  }
  return std::unexpected(Fallback::kTables);
}

RunFaces::Prepared RunFaces::Prepare(draw::FaceId id, std::uint16_t pixels, std::string_view text,
                                     draw::LetterForms forms, bool preview) noexcept {
  using Preparation = SizeMetrics::Preparation;
  using Coverage = SizeMetrics::Coverage;
  const auto role = id.family.kind;
  if (!std::ranges::contains(draw::BuiltinFace::kFiles, id)) {
    return std::unexpected(Fallback::kRole);
  }
  if (pixels < draw::BuiltinFace::kFirstSize || pixels > draw::BuiltinFace::kLastSize) {
    return std::unexpected(Fallback::kSize);
  }
  if (text.find_first_not_of(' ') == std::string_view::npos) {
    return std::unexpected(Fallback::kEmpty);
  }
  if (!SimpleText(text)) {
    // Only a preview may skip words that need shaping.
    if (preview && text.contains(' ')) {
      if (const auto* file = FileFor(id)) {
        worker_.Prefetch(*file, role, pixels, text, forms);
      }
    }
    return std::unexpected(Fallback::kCharacter);
  }
  const auto* file = FileFor(id);
  if (!file) {
    return std::unexpected(Fallback::kFile);
  }
  std::size_t match = faces_.size();
  std::size_t matches = 0;
  std::size_t spare = faces_.size();
  for (std::size_t i = 0; i < faces_.size(); ++i) {
    if (faces_[i].Size() == pixels && Info(i).selection.Id() == id) {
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
  const auto limit = Budget().selection;
  RuntimeSelection next;
  const auto measure = [&](std::size_t slot, Coverage coverage) {
    const auto bytes = storage_.size() / faces_.size();
    return worker_.Measure(
        *file, {faces_[slot], Info(slot).selection, next, pixels, storage_.subspan(slot * bytes, bytes), coverage});
  };
  const auto use = [&](std::size_t slot) {
    Info(slot).used = ++clock_;
    return faces_[slot].ForRun(text, pixels, forms);
  };
  if (match != faces_.size() && next.Select(file->Plan(), text, id, &Info(match).selection, limit, forms)) {
    const auto result = measure(match, Coverage::kExtend);
    if (result == Preparation::kReady) {
      return use(match);
    }
    if (result != Preparation::kLimit) {
      return std::unexpected(Fallback::kWorker);
    }
  }

  // Allow a second complete preview to avoid measuring a new alphabet
  // word by word. With multiple tables, the words may already fit
  // separately. If adding another table would evict one, batch the
  // missing measurements and leave the decision to the actual run.
  if (preview && matches > 1 && Info(spare).used != 0) {
    worker_.Prefetch(*file, role, pixels, text, forms);
    return {};
  }

  // Entry and table byte limits are independent. On either limit use
  // a free or least recently used slot, even for the same family and
  // size. Earlier placements already have independent picture handles.
  const RuntimeSelection empty;
  next = {};
  if (!next.Select(file->Plan(), text, id, &empty, limit, forms)) {
    if (preview) {
      worker_.Prefetch(*file, role, pixels, text, forms);
    }
    return std::unexpected(Fallback::kSelection);
  }
  const auto result = measure(spare, Coverage::kReplace);
  if (result != Preparation::kReady) {
    return std::unexpected(result == Preparation::kLimit ? Fallback::kTables : Fallback::kWorker);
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
