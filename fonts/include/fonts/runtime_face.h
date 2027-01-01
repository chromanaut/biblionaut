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
#include "fonts/font_work.h"
#include "fonts/glyph_cache.h"
#include "fonts/measurement.h"
#include "layout/face_setting.h"
#include "layout/reading_choices.h"

namespace bn::fonts {

class MetricCache;

// The glyphs that a measured face (RuntimeFace) has from one font file, as plan
// indices (draw/face_plan.h). A glyph's local number is its position in this
// list. The plan must outlive the selection.
class RuntimeSelection {
 public:
  static constexpr std::size_t kCapacity = FontBudget{}.selection;
  static_assert(kCapacity <= kSelectionLimit);
  // Selects the glyphs that `sample` needs, for font file `id`. With
  // `previous`, the new selection begins with the indices of that selection. It
  // then also fails if the plan lacks a character of `sample`. Returns false if
  // this selection already has glyphs, or if it would have more than `limit`.
  [[nodiscard]] bool Select(const draw::FacePlan& plan, std::string_view sample, draw::FaceId id = {},
                            const RuntimeSelection* previous = nullptr, std::size_t limit = kCapacity,
                            draw::LetterForms forms = {}) noexcept;
  draw::FaceId Id() const noexcept { return id_; }
  draw::FaceRole Role() const noexcept { return id_.family.kind; }
  // Returns whether the selection has every glyph that `text` needs.
  bool Covers(std::string_view text, draw::LetterForms forms = {}) const noexcept;
  std::span<const std::uint32_t> Indices() const noexcept { return std::span(indices_).first(count_); }
  // Returns the checksum for a seed (RuntimeFace::Seed()), which covers its
  // tables, the plan, this selection, and kGlyphRules.
  std::uint32_t SeedChecksum(std::span<const std::uint8_t> tables) const noexcept;
  // Valid only after Select() succeeds. FontGlyph() needs an index below
  // Indices().size().
  const draw::FacePlan& Plan() const noexcept { return *plan_; }
  std::uint32_t FontGlyph(std::size_t index) const noexcept { return Plan().FontGlyph(indices_[index]); }

 private:
  // A CommonSet has a bit for each printable ASCII character and for each
  // character from U+2010 to U+202F, such as dashes and quotation marks.
  // Covers() checks most words against these sets alone, without reading the
  // plan from flash.
  static constexpr std::size_t kCommon = 128;
  using CommonSet = std::bitset<kCommon>;
  // Returns the bit for `code`, or kCommon if a CommonSet has no bit for it.
  static constexpr std::size_t CommonBit(std::uint32_t code) noexcept {
    if (code >= ' ' && code <= '~') {
      return code - ' ';
    }
    return code >= 0x2010 && code <= 0x202F ? 96 + (code - 0x2010) : kCommon;
  }

  std::array<std::uint32_t, kSelectionLimit> indices_{};
  const draw::FacePlan* plan_ = nullptr;
  CommonSet held_;        // The characters in this selection.
  CommonSet joinFirst_;   // The first characters of the plan's ligatures.
  CommonSet joinSecond_;  // The second characters of the plan's ligatures.
  static_assert(kSelectionLimit <= UINT8_MAX);
  std::uint8_t count_ = 0;
  draw::FaceId id_{};
};

// Holds the measurements of one selection of glyphs at one size. They form a
// raster image of one face whose glyphs share a blank bitmap
// (fonts/measurement.h), so layout can use it like an installed face.
//
// RunFaces keeps several of these, and draws pages through PageGlyphs. The
// trials instead use one face alone: they call Begin(), Request() for each
// glyph of a page, and Draw() for the glyphs that the store lacks. Those
// bitmaps stay in the glyph store, so do not erase a group of the store while
// the panel uses the page.
class RuntimeFace final : public layout::ParagraphFace {
 public:
  using Work = FontWork;
  // Measures `selection` with FreeType, and keeps the tables in `storage`. Both
  // must outlive this face, which must be empty.
  [[nodiscard]] bool Measure(FT_Face font, const RuntimeSelection& selection, Work& work,
                             std::span<std::uint8_t> storage, std::uint16_t pixels,
                             ParagraphTimes* times = nullptr) noexcept;
  // A request to change the glyphs of `target` to `next`. Apply() first looks
  // in `cache`. If it returns kNeedFont, repeat the request with the font open.
  // After kLimit and kNeedFont, `target` still has its previous glyphs.
  struct Update {
    RuntimeFace& target;
    RuntimeSelection& selection;
    const RuntimeSelection& next;
    std::uint16_t pixels;
    std::span<std::uint8_t> tables;
    Coverage coverage;

    [[nodiscard]] Preparation Apply(FT_Face font, Work& work, MetricCache* cache,
                                    draw::LineMetrics lines = {}) const noexcept;
  };
  static constexpr std::size_t kMaxSeedBytes = kSeedTableBytes + 4;
  // Uses tables that the host built, instead of measuring. `seed` holds the
  // tables and their checksum, and must stay unchanged while this face is in
  // use. Returns false, and leaves the face empty, if the seed is not valid for
  // `selection` and `pixels`.
  [[nodiscard]] bool Seed(const RuntimeSelection& selection, std::uint16_t pixels,
                          std::span<const std::uint8_t> seed) noexcept;
  // Empties the face. Call this only when nothing uses its tables. The handles
  // in PageGlyphs do not use them.
  void Reset() noexcept;
  std::span<const std::uint8_t> Tables() const noexcept { return tables_; }
  std::size_t Count() const noexcept { return selection_ != nullptr ? selection_->Indices().size() : 0; }

  // A trial with one size replaces only text at the body size.
  std::uint16_t SizeFor(std::uint16_t, std::uint16_t scale) const noexcept override {
    return scale == 1000 ? Size() : 0;
  }
  std::uint16_t Size() const noexcept { return selection_ != nullptr ? image_.FaceAt(0).Size() : 0; }
  // Return the face, or an invalid one if it lacks a glyph that `text` needs or
  // has another size.
  draw::Face For(std::string_view text, std::uint16_t pixels) const noexcept override;
  draw::Face ForRun(std::string_view text, std::uint16_t pixels, draw::LetterForms forms) const noexcept;
  // Returns the local number of `glyph`, or nothing if another face returned
  // it.
  std::optional<std::uint32_t> Handle(const draw::Glyph& glyph) const noexcept;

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

// Identifies the glyphs that a page places, and finds their bitmaps.
//
// RunFaces can replace a measured face while the page still shows its glyphs.
// The page therefore records each glyph's font file, its number in that file,
// its size, and its measurements. A handle refers to this record, and the
// panel's list of placements stores the handle.
//
// Call Keep() for each glyph that the page places. Then, each time the panel
// needs bitmaps, call Begin(), Request() for each handle, and
// RunFaces::Resolve(). Resolve() looks in RAM, in the glyph store, and on the
// card, and draws the bitmaps that none of them has. PictureAt() then returns
// each bitmap, which does not move until Clear() ends the page. Bitmaps that
// the cache copied to RAM can remain for later pages.
class PageGlyphs {
 public:
  struct Counts {
    unsigned hits = 0;
    unsigned misses = 0;
    unsigned drawn = 0;
  };
  static constexpr auto kBytes = FontBudget{}.pictureBytes;
  static constexpr auto kCapacity = FontBudget{}.pageHandles;
  // Whether the cache keeps bitmaps in RAM after Clear().
  enum class Retention : std::uint8_t { kPage, kAcrossPages };
  // Sets the cache up in `storage`, which must have budget.pictureBytes.
  void Bind(std::span<std::uint8_t> storage, Retention retention = Retention::kPage, FontBudget budget = {}) noexcept;
  bool Bound() const noexcept { return !handles_.empty(); }
  // Ends the page. Every handle and every bitmap of it becomes invalid.
  void Clear() noexcept;
  // Returns the handle of a glyph that the page places, which is the same for
  // every use on the page. Allocates it in `spare` if the page already uses
  // every handle of the budget.
  // Returns UINT32_MAX, which Request() rejects, for glyph 0, or if neither has
  // space.
  [[nodiscard]] std::uint32_t Keep(draw::FaceRole role, std::uint32_t font, std::uint16_t pixels, std::uint32_t glyph,
                                   const draw::Glyph& measured, draw::PageInk* spare = nullptr,
                                   std::uint8_t style = 0) noexcept;
  // Starts to resolve the page, and clears the earlier requests. A second pass
  // over the same page reuses its bitmaps. Bitmaps that do not fit in the cache
  // go to `spare`, whose bytes must stay valid until Clear(), because
  // CardGlyphs::Save() reads them after the refresh.
  void Begin(draw::PageInk* spare = nullptr) noexcept;
  // Sets the role and the size that the cache keeps longest after a page that
  // needed `spare`. Call this after Begin().
  void Prefer(draw::FaceRole role, std::uint16_t pixels) noexcept {
    preferredRole_ = role;
    preferredSize_ = pixels;
  }
  [[nodiscard]] bool Request(std::uint32_t handle) noexcept;
  // Finds the requested bitmaps in RAM and in the glyph store.
  void Find(draw::GlyphStore& store) noexcept;
  // Returns whether the page still lacks a requested bitmap from file `id`.
  bool NeedsDraw(draw::FaceId id) const noexcept;
  // Returns the number of bitmaps that only RAM has, for CardGlyphs::Save().
  unsigned Pending() const noexcept { return pending_; }
  // Draws the requested bitmaps that the page still lacks from file `id`, and
  // writes them to the store, or to RAM if the store does not accept them.
  // Returns false if it could not draw or keep all of them. Call this on the
  // font worker.
  [[nodiscard]] bool Draw(FT_Face font, draw::FaceId id, const draw::FacePlan& plan, draw::GlyphStore& store,
                          RuntimeFace::Work& work) noexcept;
  // Returns a bitmap, at the same address until Clear(), or an empty span if
  // the page has none for the handle.
  std::span<const std::uint8_t> PictureAt(std::uint32_t handle) const noexcept;
  std::size_t Count() const noexcept { return count_; }
  draw::FaceRole RoleAt(std::size_t handle) const noexcept { return At(handle).role; }
  std::uint16_t SizeAt(std::size_t handle) const noexcept { return At(handle).pixels; }
  Counts Totals() const noexcept { return totals_; }
  // Copies bitmaps from the glyph store to RAM, for later pages. Call this
  // after the page has every bitmap.
  void Retain() noexcept;
  // Counts for diagnostics. Reused() counts the requests for which an earlier
  // page left the bitmap in RAM. RamCount() covers this page, and RamBytes()
  // also covers bitmaps from earlier pages.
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
  Counts totals_;
};

// The text sizes that the reader can choose. A book's styles can make a run
// larger or smaller than these (RunFaces::RunSizes()).
inline constexpr layout::BodyRange kRuntimeBodySizes{22, 38};

// Measures all the glyphs of a block's text in one job of the font worker, so
// that layout then finds the measurements in the metric cache. The text can
// need more glyphs than one RuntimeFace holds. Call Collect(), then Measure()
// with the same cache, unchanged. If either fails, layout measures the glyphs
// later, as it needs them.
class MetricBatch {
 public:
  // Lists the glyphs that `cache` lacks. Skips words that the built-in file
  // cannot draw. Returns false if there is nothing to measure.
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

// Supplies measured faces of the built-in TrueType files to the book viewer,
// for each stretch of text (docs/fonts.md, The font for each word).
//
// ForRun() returns a face that has every glyph of the stretch, and can add a
// second face for symbols that the first file lacks. If it returns an invalid
// face, layout uses the interface's face instead. This class has only a few
// measured faces and mapped plans, and replaces the least recently used. A
// returned face is therefore valid only until the next request. Placement
// converts each glyph to a handle with Handle() before it requests another
// stretch.
//
// Call Configure() before any other request. The worker opens the files, and
// runs the jobs that need FreeType. It must outlive this object, as must
// `faces` and `storage`.
//
// Unavailable() counts temporary failures, such as a mapping that failed. If it
// rises during layout, the same layout can give another result later, so do not
// save its page counts.
class RunFaces final : public layout::RunFaceSource {
 public:
  // The reason why ForRun() returned no face. The diagnostic stream contains
  // these numbers, so add new reasons at the end.
  enum class Fallback : std::uint8_t {
    kRole = 1,   // The family is not a built-in one.
    kSize,       // The size is outside RunSizes().
    kEmpty,      // The text has only spaces.
    kCharacter,  // The text needs shaping, or has a control character.
    kFile,       // The file could not be mapped.
    kSelection,  // The file lacks a character, or the text needs too many glyphs.
    kTables,     // The measured tables do not fit.
    kWorker,     // The worker failed.
  };
  static constexpr std::size_t kSlots = FontBudget{}.metricSlots;
  using FileResult = std::expected<const draw::BuiltinFace*, draw::FontStatus>;
  // The part of a file to map: its plan and measurements, as the book viewer
  // does, or all of it, as the trials do.
  enum class Access : std::uint8_t { kPlan, kFile };
  // Opens file `id` in `pack`. Returns kBadImage if the file's checksum differs
  // from the checksum in this firmware.
  static FileResult OpenBuiltin(draw::BuiltinFace& file, core::ByteMap& pack, draw::FaceId id,
                                draw::BuiltinFace::FileChecks& checks, Access access) noexcept;
  static constexpr std::size_t kMappings = kSlots;
  // The jobs that need the card, a mapping, or FreeType. Each call returns when
  // its job is done.
  class Worker {
   public:
    // Opens file `id` in `file`, in place of the file that it had.
    virtual FileResult OpenFile(draw::BuiltinFace& file, draw::FaceId id) noexcept = 0;
    // Supplies bitmaps from the card. If RAM and flash lack a bitmap, Resolve()
    // calls this once, before it calls Draw().
    virtual void Load(PageGlyphs& page) noexcept = 0;
    virtual bool Draw(PageGlyphs& page, draw::FaceId id, const draw::BuiltinFace& file) noexcept = 0;
    // Measures the glyphs of a block in advance (MetricBatch).
    virtual void Prefetch(const draw::BuiltinFace& file, draw::FaceRole role, std::uint16_t pixels,
                          std::string_view text, draw::LetterForms forms) noexcept = 0;
    virtual Preparation Measure(const draw::BuiltinFace& file, const RuntimeFace::Update& update) noexcept = 0;
    virtual bool CapitalWork(const draw::BuiltinFace& file, layout::CapitalJob& job) noexcept = 0;
    // Reports that ForRun() returned no face.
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
  // Returns file `id` with its plan mapped, or null if it cannot be opened. The
  // pointer is valid until the next request for a file.
  const draw::BuiltinFace* FileFor(draw::FaceId id) noexcept;
  draw::LineMetrics Metrics(draw::FaceId id, std::uint16_t pixels) noexcept override;
  bool CapitalWork(layout::CapitalJob& job) noexcept override;
  bool Placeholder(draw::FaceId id, std::uint16_t pixels, draw::Glyph& glyph) noexcept override;
  // Allocates the memory of the FontBudget for this much PSRAM, or of a smaller
  // budget if the heap has no block for it. Without PSRAM, or if every
  // allocation fails, this object uses `faces`, `storage`, and the memory that
  // BindPage() receives.
  void Configure(std::size_t heapPsramBytes) noexcept;
  FontBudget Budget() const noexcept { return extra_ ? extra_->budget : FontBudget{}; }
  // Returns the number of bytes that BindPage() needs in `fallback`, or zero if
  // this object has its own memory for bitmaps.
  std::size_t PageBytes() const noexcept { return extra_ ? 0 : PageGlyphs::kBytes; }
  void BindPage(PageGlyphs& page, std::span<std::uint8_t> fallback, PageGlyphs::Retention retention) noexcept;
  draw::FaceRole RoleAt(std::size_t slot) const noexcept { return Info(slot).selection.Role(); }
  const RuntimeFace& FaceAt(std::size_t slot) const noexcept { return faces_[slot]; }
  // Returns the handle in `page` of a glyph that ForRun()'s faces returned, or
  // nothing for a glyph of another face.
  std::optional<std::uint32_t> Handle(const draw::Glyph& glyph, PageGlyphs& page,
                                      draw::PageInk* spare = nullptr) const noexcept;
  // Finds or draws every requested bitmap of `page`. Returns false if one is
  // missing.
  [[nodiscard]] bool Resolve(PageGlyphs& page, draw::GlyphStore& store) noexcept;
  void Prefetch(draw::FaceId id, std::uint16_t pixels, std::string_view text,
                draw::LetterForms forms = {}) noexcept override;
  draw::Face ForRun(draw::FaceId id, std::uint16_t pixels, std::string_view text, draw::LetterForms forms = {},
                    draw::Face* fallback = nullptr) noexcept override;

 private:
  using Prepared = std::expected<draw::Face, Fallback>;
  // Prepares `id` for the characters that its file has, and one other file for
  // the rest, in `fallback`.
  Prepared WithSymbols(draw::FaceId id, std::uint16_t pixels, std::string_view text, draw::LetterForms forms,
                       draw::Face& fallback) noexcept;
  // Finds or measures a face of file `id` that has every glyph of `text`. With
  // `preview`, the text is a whole block, and a failure only means that layout
  // measures later.
  Prepared Prepare(draw::FaceId id, std::uint16_t pixels, std::string_view text, draw::LetterForms forms,
                   bool preview) noexcept;
  struct Slot {
    RuntimeSelection selection;
    std::uint32_t used = 0;
  };
  // A file with its plan mapped.
  struct Mapping {
    draw::BuiltinFace file;
    draw::FaceId id{};
    std::uint32_t used = 0;
  };
  // The memory that Configure() allocates.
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
  // Records which file has each of the last symbols that the mono file lacks.
  // An entry is the code point multiplied by the number of sources, plus the
  // number of the source.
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

}  // namespace bn::fonts
