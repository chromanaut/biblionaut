#pragma once

#include <ft2build.h>  // IWYU pragma: keep (defines FT_FREETYPE_H)
#include FT_FREETYPE_H

#include <array>
#include <bitset>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <memory>
#include <optional>
#include <span>
#include <string_view>

#include "core/byte_map.h"
#include "draw/builtin_face.h"
#include "draw/face_plan.h"
#include "draw/font.h"
#include "draw/glyph_store.h"
#include "draw/page_ink.h"
#include "font/glyph_cache.h"
#include "font/paragraph_trial.h"
#include "font/reader_measure.h"
#include "font/size_metrics.h"
#include "layout/face_setting.h"
#include "layout/reading_choices.h"

namespace bn::font_tool {

class MetricCache;

// Local glyph numbers index this list, including ligature outputs.
// Keep the bound plan alive and unchanged.
class RuntimeSelection {
 public:
  static constexpr std::size_t kCapacity = FontBudget{}.selection;
  static_assert(kCapacity <= kTrialGlyphs);
  // A growing selection requires full coverage and preserves the previous
  // indices. Check it before opening the font or borrowing the decoder.
  [[nodiscard]] bool Select(const draw::FacePlan& plan, std::string_view sample = kRuntimeSample, draw::FaceId id = {},
                            const RuntimeSelection* previous = nullptr, std::size_t limit = kCapacity,
                            draw::LetterForms forms = {}) noexcept;
  draw::FaceId Id() const noexcept { return id_; }
  draw::FaceRole Role() const noexcept { return id_.family.kind; }
  bool Covers(std::string_view text, draw::LetterForms forms = {}) const noexcept;
  std::span<const std::uint32_t> Indices() const noexcept { return std::span(indices_).first(count_); }
  // Bind the read-only metrics to the plan, local glyph numbering and
  // drawing rules used to look up pictures in the store.
  std::uint32_t SeedChecksum(std::span<const std::uint8_t> tables) const noexcept;
  // After Select succeeds, use only indices below Indices().size().
  const draw::FacePlan& Plan() const noexcept { return *plan_; }
  std::uint32_t FontGlyph(std::size_t index) const noexcept { return Plan().FontGlyph(indices_[index]); }

 private:
  std::array<std::uint32_t, kTrialGlyphs> indices_{};
  const draw::FacePlan* plan_ = nullptr;
  static_assert(kTrialGlyphs <= UINT8_MAX);
  std::uint8_t count_ = 0;
  draw::FaceId id_{};
};

// One selection at one size. The worker can close FreeType
// between measuring the face and drawing a page. Only the glyph store has
// pictures. Never erase a group while the panel still uses the page.
class RuntimeFace final : public layout::ParagraphFace {
 public:
  using Work = ReaderMeasure::Work;
  // The caller keeps the selection and table storage alive for this face.
  [[nodiscard]] bool Measure(FT_Face font, const RuntimeSelection& selection, Work& work,
                             std::span<std::uint8_t> storage, std::uint16_t pixels = kRuntimeSize,
                             ParagraphTimes* times = nullptr) noexcept;
  // A synchronous request. Both extension and replacement leave the
  // previous selection usable on a limit or a measurement cache miss.
  // Only kNeedFont calls for retrying the same request with FreeType.
  struct Update {
    RuntimeFace& target;
    RuntimeSelection& selection;
    const RuntimeSelection& next;
    std::uint16_t pixels;
    std::span<std::uint8_t> tables;
    SizeMetrics::Coverage coverage;

    [[nodiscard]] SizeMetrics::Preparation Apply(FT_Face font, Work& work, MetricCache* cache,
                                                 draw::LineMetrics lines = {}) const noexcept;
  };
  static constexpr std::size_t kMaxSeedBytes = ReaderMeasure::kTableBytes + 4;
  // A valid seed supplies its tables directly. Keep its bytes unchanged
  // for the lifetime of this face. A rejected seed leaves the slot free.
  [[nodiscard]] bool Seed(const RuntimeSelection& selection, std::uint16_t pixels,
                          std::span<const std::uint8_t> seed) noexcept;
  // Only after every user of the local tables has retired. PageGlyphs
  // keeps independent handles.
  void Reset() noexcept;
  std::span<const std::uint8_t> Tables() const noexcept { return tables_; }
  std::size_t Count() const noexcept { return selection_ != nullptr ? selection_->Indices().size() : 0; }

  // The single-size control substitutes its measured face only at 1 em.
  std::uint16_t SizeFor(std::uint16_t, std::uint16_t scale) const noexcept override {
    return scale == 1000 ? Size() : 0;
  }
  std::uint16_t Size() const noexcept { return selection_ != nullptr ? image_.FaceAt(0).Size() : 0; }
  draw::Face For(std::string_view text, std::uint16_t pixels) const noexcept override;
  draw::Face ForRun(std::string_view text, std::uint16_t pixels, draw::LetterForms forms) const noexcept;
  // Local glyph numbers and offsets can coincide with an installed face.
  std::optional<std::uint32_t> Handle(const draw::Glyph& glyph) const noexcept;

  // Start each resolution with Begin, then request each placed local
  // glyph index. Run Draw once if there are any misses.
  void Begin() noexcept;
  [[nodiscard]] bool Request(std::uint32_t index, draw::GlyphStore& store) noexcept;
  [[nodiscard]] bool Draw(FT_Face font, draw::GlyphStore& store, Work& work) noexcept;
  std::span<const std::uint8_t> PictureAt(std::uint32_t index) const noexcept {
    return index < Count() && index < pictures_.size() ? pictures_[index] : std::span<const std::uint8_t>{};
  }

  unsigned hits = 0;
  unsigned misses = 0;
  unsigned drawn = 0;

 private:
  draw::GlyphKey Key(std::size_t index) const noexcept;
  bool Find(std::size_t index, draw::GlyphStore& store) noexcept;

  static constexpr auto kCapacity = RuntimeSelection::kCapacity;
  std::span<const std::uint8_t> tables_;
  std::array<std::span<const std::uint8_t>, kCapacity> pictures_{};
  std::bitset<kCapacity> needed_;
  draw::FontImage image_;
  const RuntimeSelection* selection_ = nullptr;
};

// A page can refer to several measured sizes of one font. Each slot
// identifies an immutable (font, size) selection until the page retires.
// The caller owns the slots and shares a single Work across them.
class RuntimeSizes final : public layout::ParagraphFace {
 public:
  static constexpr std::size_t kThreeSizeBytes = 3904;
  // Pack the tables consecutively. If any size fails, discard the group
  // before attaching it to the viewer.
  [[nodiscard]] bool Measure(FT_Face font, const RuntimeSelection& selection, RuntimeFace::Work& work,
                             std::span<std::uint8_t> storage, std::span<const std::uint16_t> pixels,
                             ParagraphTimes* times = nullptr) noexcept;
  explicit RuntimeSizes(std::span<RuntimeFace> faces) noexcept : faces_(faces) {}
  draw::Face For(std::string_view text, std::uint16_t pixels) const noexcept override;
  std::optional<std::uint32_t> Handle(const draw::Glyph& glyph) const noexcept;
  struct Counts {
    unsigned hits = 0;
    unsigned misses = 0;
    unsigned drawn = 0;
  };
  Counts Totals() const noexcept;
  void Begin() noexcept;
  [[nodiscard]] bool Draw(FT_Face font, draw::GlyphStore& store, RuntimeFace::Work& work) noexcept;
  [[nodiscard]] bool Request(std::uint32_t handle, draw::GlyphStore& store) noexcept;
  std::span<const std::uint8_t> PictureAt(std::uint32_t handle) const noexcept;

 private:
  std::span<RuntimeFace> faces_;
};

// A placed glyph outlives the measurement tables that produced it.
// Keep its file glyph, size and expected metrics until the panel clears.
// Handles name resident or page-only slots in placement order.
// No flash reference or borrowed slot survives Clear().
class PageGlyphs {
 public:
  static constexpr auto kBytes = FontBudget{}.pictureBytes;
  static constexpr auto kCapacity = FontBudget{}.pageHandles;
  enum class Retention : std::uint8_t { kPage, kAcrossPages };
  void Bind(std::span<std::uint8_t> storage, Retention retention = Retention::kPage, FontBudget budget = {}) noexcept;
  bool Bound() const noexcept { return !handles_.empty(); }
  void Clear() noexcept;
  // Record during placement. An exhausted table returns UINT32_MAX,
  // which Request rejects. A repeated glyph keeps its original handle.
  [[nodiscard]] std::uint32_t Keep(draw::FaceRole role, std::uint32_t font, std::uint16_t pixels, std::uint32_t glyph,
                                   const draw::Glyph& measured, draw::PageInk* spare = nullptr,
                                   std::uint8_t style = 0) noexcept;
  // Each resolution requests only the handles still in the panel list.
  // A second resolution can reuse pictures until Clear retires the page.
  // Optional extra ink belongs to this page only. It must stay valid
  // through Clear, including when the card saves pictures after refresh.
  void Begin(draw::PageInk* spare = nullptr) noexcept;
  // Prefer this family and size when retiring a crowded page. Set
  // after Begin. The choice never changes a live handle or picture.
  void Prefer(draw::FaceRole role, std::uint16_t pixels) noexcept {
    preferredRole_ = role;
    preferredSize_ = pixels;
  }
  [[nodiscard]] bool Request(std::uint32_t handle) noexcept;
  // Look up all families before asking slower storage for any misses.
  void Find(draw::GlyphStore& store) noexcept;
  bool NeedsDraw(draw::FaceId id) const noexcept;
  unsigned Pending() const noexcept { return pending_; }
  [[nodiscard]] bool Draw(FT_Face font, draw::FaceId id, const draw::FacePlan& plan, draw::GlyphStore& store,
                          RuntimeFace::Work& work) noexcept;
  // Resolved RAM pictures stay at a stable address until Clear().
  std::span<const std::uint8_t> PictureAt(std::uint32_t handle) const noexcept;
  std::size_t Count() const noexcept { return count_; }
  draw::FaceRole RoleAt(std::size_t handle) const noexcept { return At(handle).role; }
  std::uint16_t SizeAt(std::size_t handle) const noexcept { return At(handle).pixels; }
  RuntimeSizes::Counts Totals() const noexcept { return totals_; }
  // After all misses have ink, retain mapped pictures in spare RAM.
  void Retain() noexcept;
  // Reused counts requests served by earlier pages. RamCount covers
  // the current page, while RamBytes includes retired pictures too.
  unsigned Reused() const noexcept { return reused_; }
  std::size_t Resident() const noexcept { return cache_.Count(); }
  unsigned RamCount() const noexcept { return ramCount_; }
  std::size_t RamBytes() const noexcept { return cache_.Bytes() + SpillBytes(); }
  std::size_t SpillBytes() const noexcept { return spillBytes_; }
  std::size_t ExtraHandles() const noexcept { return count_ > handles_.size() ? count_ - handles_.size() : 0; }
  std::size_t HandleBytes() const noexcept { return handleBytes_; }

 private:
  friend class CardGlyphs;
  GlyphCache::Index Slot(std::size_t handle) const noexcept {
    return handle < handles_.size() ? handles_[handle] : cache_.ExtraIndex(handle - handles_.size());
  }
  GlyphCache::Entry& At(std::size_t handle) noexcept { return cache_.At(Slot(handle)); }
  const GlyphCache::Entry& At(std::size_t handle) const noexcept { return cache_.At(Slot(handle)); }
  std::size_t spillBytes_ = 0;
  std::size_t handleBytes_ = 0;
  bool Supply(const draw::GlyphKey& key, draw::FaceRole role, const draw::StoredGlyph& glyph) noexcept;
  bool Copy(GlyphCache::Entry& entry, std::span<const std::uint8_t> ink) noexcept;
  draw::PageInk* spare_ = nullptr;
  unsigned pending_ = 0;
  GlyphCache cache_;
  std::span<GlyphCache::Index> handles_;
  Retention retention_ = Retention::kPage;
  draw::FaceRole preferredRole_ = draw::FaceRole::kSerif;
  std::uint16_t preferredSize_ = 0;
  GlyphCache::Index count_ = 0;
  unsigned reused_ = 0;
  unsigned ramCount_ = 0;
  RuntimeSizes::Counts totals_;
};

// Reader body settings. CSS can select sizes outside this range.
inline constexpr layout::BodyRange kRuntimeBodySizes{22, 38};

// A preview can span several layout tables. Collect its missing file
// glyphs before opening FreeType. Keep the cache unchanged between
// collection and measurement. A failed preview leaves demand layout intact.
class MetricBatch {
 public:
  bool Collect(const draw::FacePlan& plan, std::uint16_t pixels, std::string_view text, const MetricCache& cache,
               draw::LetterForms forms = {}) noexcept;
  std::size_t Count() const noexcept { return count_; }
  [[nodiscard]] bool Measure(FT_Face font, const draw::FacePlan& plan, RuntimeFace::Work& work,
                             MetricCache& cache) const noexcept;

 private:
  std::array<std::uint16_t, 128> glyphs_{};
  std::size_t count_ = 0;
  std::uint32_t checksum_ = 0;
  std::uint16_t pixels_ = 0;
};

// Each run borrows one table per contributing face.
// Placement copies the identity of each glyph before
// another run can replace its table.
class RunFaces final : public layout::RunFaceSource {
 public:
  // Values appear in diagnostic traces. Exclude speculative previews.
  enum class Fallback : std::uint8_t { kRole = 1, kSize, kEmpty, kCharacter, kFile, kSelection, kTables, kWorker };
  static constexpr std::size_t kSlots = FontBudget{}.metricSlots;
  using FileResult = std::expected<const draw::BuiltinFace*, draw::FontStatus>;
  enum class Access : std::uint8_t { kPlan, kFile };
  // The run worker needs only the plan until a cache miss. The
  // single-face controls borrow the complete file for their lifetime.
  static FileResult OpenBuiltin(draw::BuiltinFace& file, core::ByteMap& pack, draw::FaceId id,
                                draw::BuiltinFace::FileChecks& checks, Access access) noexcept;
  static constexpr std::size_t kMappings = kSlots;
  class Worker {
   public:
    // Rebind only this file. Its borrowers have already retired.
    virtual FileResult OpenFile(draw::BuiltinFace& file, draw::FaceId id) noexcept = 0;
    // Called once after RAM and flash lookups and before opening any font.
    virtual void Load(PageGlyphs& page) noexcept = 0;
    virtual bool Draw(PageGlyphs& page, draw::FaceId id, const draw::BuiltinFace& file) noexcept = 0;
    virtual void Prefetch(const draw::BuiltinFace& file, draw::FaceRole role, std::uint16_t pixels,
                          std::string_view text, draw::LetterForms forms) noexcept = 0;
    virtual SizeMetrics::Preparation Measure(const draw::BuiltinFace& file,
                                             const RuntimeFace::Update& update) noexcept = 0;
    virtual bool CapitalWork(const draw::BuiltinFace& file, layout::CapitalJob& job) noexcept = 0;
    virtual void Declined(Fallback why) noexcept = 0;

   protected:
    ~Worker() = default;
  };

  RunFaces(Worker& worker, std::span<RuntimeFace, kSlots> faces, std::span<std::uint8_t> storage) noexcept
      : worker_(worker), faces_(faces), storage_(storage) {}
  layout::BodyRange BodySizes(draw::FamilyId family) const noexcept override;
  std::uint32_t LayoutChecksum(std::uint32_t image) const noexcept override;
  std::uint32_t Unavailable() const noexcept override { return unavailable_; }
  layout::BodyRange RunSizes() const noexcept override {
    return {draw::BuiltinFace::kFirstSize, draw::BuiltinFace::kLastSize};
  }
  draw::FaceId Resolve(draw::FaceId id) const noexcept override {
    if (id.family.kind == draw::FaceRole::kMono) {
      id.style &= draw::kBold;
    }
    return id;
  }
  // The returned file is borrowed until the next file request.
  const draw::BuiltinFace* FileFor(draw::FaceId id) noexcept;
  draw::LineMetrics Metrics(draw::FaceId id, std::uint16_t pixels) noexcept override;
  bool CapitalWork(layout::CapitalJob& job) noexcept override;
  bool Placeholder(draw::FaceId id, std::uint16_t pixels, draw::Glyph& glyph) noexcept override;
  // Before measuring any runs. The default borrows the three small
  // control slots and the viewer's page allocation. Larger profiles
  // own their storage and leave the viewer's own pictures intact.
  void Configure(std::size_t heapPsramBytes) noexcept;
  FontBudget Budget() const noexcept { return extra_ ? extra_->budget : FontBudget{}; }
  std::size_t PageBytes() const noexcept { return extra_ ? 0 : PageGlyphs::kBytes; }
  void BindPage(PageGlyphs& page, std::span<std::uint8_t> fallback, PageGlyphs::Retention retention) noexcept;
  draw::FaceRole RoleAt(std::size_t slot) const noexcept { return Info(slot).selection.Role(); }
  const RuntimeFace& FaceAt(std::size_t slot) const noexcept { return faces_[slot]; }
  std::optional<std::uint32_t> Handle(const draw::Glyph& glyph, PageGlyphs& page,
                                      draw::PageInk* spare = nullptr) const noexcept;
  [[nodiscard]] bool Resolve(PageGlyphs& page, draw::GlyphStore& store) noexcept;
  void Prefetch(draw::FaceId id, std::uint16_t pixels, std::string_view text,
                draw::LetterForms forms = {}) noexcept override;
  draw::Face ForRun(draw::FaceId id, std::uint16_t pixels, std::string_view text, draw::LetterForms forms = {},
                    draw::Face* fallback = nullptr) noexcept override;

 private:
  using Prepared = std::expected<draw::Face, Fallback>;
  Prepared WithSymbols(draw::FaceId id, std::uint16_t pixels, std::string_view text, draw::LetterForms forms,
                       draw::Face& fallback) noexcept;
  Prepared Prepare(draw::FaceId id, std::uint16_t pixels, std::string_view text, draw::LetterForms forms,
                   bool preview) noexcept;
  struct Slot {
    RuntimeSelection selection;
    std::uint32_t used = 0;
  };
  // Own the mapping alongside its LRU stamp. A larger measurement
  // cache should not lose its tables when the fourth style is used.
  struct Mapping {
    draw::BuiltinFace file;
    draw::FaceId id{};
    std::uint32_t used = 0;
  };
  struct Expanded {
    std::array<Mapping, FontBudget::kMostPlans> mappings;
    FontBudget budget;
    std::unique_ptr<Slot[]> slots;
    std::unique_ptr<RuntimeFace[]> faces;
    std::unique_ptr<std::uint8_t[]> tables;
    std::unique_ptr<std::uint8_t[]> pictures;
  };
  const Slot& Info(std::size_t i) const noexcept { return extra_ ? extra_->slots[i] : small_[i]; }
  Slot& Info(std::size_t i) noexcept { return extra_ ? extra_->slots[i] : small_[i]; }
  std::array<Mapping, kMappings> mappings_{};
  // Code point and source number only. No pointers into borrowed maps.
  std::array<std::uint32_t, 16> symbols_{};
  std::uint8_t nextSymbol_ = 0;
  std::uint32_t clock_ = 0;
  std::uint32_t unavailable_ = 0;
  Worker& worker_;
  std::span<RuntimeFace> faces_;
  std::span<std::uint8_t> storage_;
  std::array<Slot, kSlots> small_{};
  std::unique_ptr<Expanded> extra_;
};

// The three-size comparison keeps the same handles as the eager control.
// Only the order in which it packs the tables depends on the book.
class DemandSizes final : public layout::ParagraphFace {
 public:
  static constexpr std::size_t kSizes = 3;
  class Worker {
   public:
    virtual void MeasureSize(RuntimeFace& face, std::uint16_t pixels, std::span<std::uint8_t> storage) noexcept = 0;

   protected:
    ~Worker() = default;
  };

  // Fixed controls use an explicit list. The adjustable trial derives
  // the same three CSS scales from each new body choice.
  DemandSizes(Worker& worker, const RuntimeSelection& selection, std::span<RuntimeFace, kSizes> faces,
              std::span<const std::uint16_t, kSizes> pixels, std::span<std::uint8_t> storage) noexcept
      : worker_(worker),
        selection_(selection),
        faces_(faces),
        pixels_{pixels[0], pixels[1], pixels[2]},
        storage_(storage) {}
  DemandSizes(Worker& worker, const RuntimeSelection& selection, std::span<RuntimeFace, kSizes> faces,
              std::span<std::uint8_t> storage) noexcept
      : worker_(worker), selection_(selection), faces_(faces), storage_(storage), adjustable_(true) {}
  layout::BodyRange BodySizes(draw::FamilyId family) const noexcept override;
  void ChooseBody(std::uint16_t pixels) noexcept override;

  // After the saved book page is shown, before the next Begin(). Save
  // only a single visible size, even if other tables are resident. Use
  // a separate output buffer. Zero means there is no seed to keep.
  [[nodiscard]] std::size_t SavePageSeed(std::span<std::uint8_t> out) const noexcept;
  // After choosing the body, before layout. Keep the restored tables
  // inside the existing table budget. The input may already be at the
  // start of that buffer. A miss leaves all sizes available to measure.
  [[nodiscard]] bool RestorePageSeed(std::span<const std::uint8_t> seed) noexcept;

  // Install before layout. Never change an earlier fallback decision.
  [[nodiscard]] bool Seed(std::uint16_t pixels, std::span<const std::uint8_t> seed) noexcept;
  draw::Face For(std::string_view text, std::uint16_t pixels) const noexcept override;

 private:
  Worker& worker_;
  const RuntimeSelection& selection_;
  std::span<RuntimeFace, kSizes> faces_;
  std::array<std::uint16_t, kSizes> pixels_{};
  std::span<std::uint8_t> storage_;
  mutable std::size_t used_ = 0;
  bool adjustable_ = false;
  mutable std::array<bool, kSizes> attempted_{};
};

}  // namespace bn::font_tool
