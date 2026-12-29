#pragma once

#include <ft2build.h>  // IWYU pragma: keep (defines FT_FREETYPE_H)
#include FT_FREETYPE_H

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

#include "draw/builtin_face.h"
#include "draw/face_plan.h"
#include "draw/font.h"
#include "draw/glyph_store.h"
#include "font/paragraph_trial.h"
#include "font/reader_measure.h"
#include "layout/face_setting.h"
#include "layout/reading_choices.h"

namespace bn::font_tool {

// Local glyph numbers index this list, including ligature outputs.
// Keep the bound plan alive and unchanged.
class RuntimeSelection {
 public:
  static constexpr std::size_t kCapacity = 40;
  static_assert(kCapacity <= kTrialGlyphs);
  // A growing selection requires full coverage and preserves the previous
  // indices. Check it before opening the font or borrowing the decoder.
  [[nodiscard]] bool Select(const draw::FacePlan& plan, std::string_view sample = kRuntimeSample,
                            draw::FaceRole role = draw::FaceRole::kSerif,
                            const RuntimeSelection* previous = nullptr) noexcept;
  draw::FaceRole Role() const noexcept { return role_; }
  bool Covers(std::string_view text) const noexcept;
  std::span<const std::uint32_t> Indices() const noexcept { return std::span(indices_).first(count_); }
  // Bind the read-only metrics to the plan, local glyph numbering and
  // drawing rules used to look up pictures in the store.
  std::uint32_t SeedChecksum(std::span<const std::uint8_t> tables) const noexcept;
  // After Select succeeds, use only indices below Indices().size().
  const draw::FacePlan& Plan() const noexcept { return *plan_; }
  std::uint32_t FontGlyph(std::size_t index) const noexcept { return Plan().FontGlyph(indices_[index]); }

 private:
  std::array<std::uint32_t, kCapacity> indices_{};
  const draw::FacePlan* plan_ = nullptr;
  static_assert(kCapacity <= UINT8_MAX);
  std::uint8_t count_ = 0;
  draw::FaceRole role_ = draw::FaceRole::kSerif;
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
  // Add a stretch without changing previous glyph handles. Reacquire
  // the view after each extension. A limit leaves the old tables intact.
  [[nodiscard]] bool Extend(FT_Face font, RuntimeSelection& selection, const RuntimeSelection& next,
                            std::uint16_t pixels, Work& work, std::span<std::uint8_t> storage) noexcept;
  static constexpr std::size_t kMaxSeedBytes = ReaderMeasure::kTableBytes + 4;
  // A valid seed supplies its tables directly. Keep its bytes unchanged
  // for the lifetime of this face. A rejected seed leaves the slot free.
  [[nodiscard]] bool Seed(const RuntimeSelection& selection, std::uint16_t pixels,
                          std::span<const std::uint8_t> seed) noexcept;
  // Only after the page and every style referring to this face retire.
  void Reset() noexcept;
  std::span<const std::uint8_t> Tables() const noexcept { return tables_; }
  std::size_t Count() const noexcept { return selection_ != nullptr ? selection_->Indices().size() : 0; }

  // The single-size control substitutes its measured face only at 1 em.
  std::uint16_t SizeFor(std::uint16_t, std::uint16_t scale) const noexcept override {
    return scale == 1000 ? Size() : 0;
  }
  std::uint16_t Size() const noexcept { return selection_ != nullptr ? image_.FaceAt(0).Size() : 0; }
  draw::Face For(std::string_view text, std::uint16_t pixels) const noexcept override;
  // Local glyph numbers and offsets can coincide with an installed face.
  std::optional<std::uint32_t> Handle(const draw::Glyph& glyph) const noexcept;

  // Start each resolution with Begin, then request each placed local
  // glyph index. Run Draw once if there are any misses.
  void Begin() noexcept;
  [[nodiscard]] bool Request(std::uint32_t index, draw::GlyphStore& store) noexcept;
  [[nodiscard]] bool Draw(FT_Face font, draw::GlyphStore& store, Work& work) noexcept;
  std::span<const std::uint8_t> PictureAt(std::uint32_t index) const noexcept {
    return index < Count() ? pictures_[index] : std::span<const std::uint8_t>{};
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
  std::array<bool, kCapacity> needed_{};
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

// Each slot belongs to a (family, size) pair. A placed glyph pins its
// slot until the panel discards the list. Only append to a pinned slot.
class RunFaces final : public layout::RunFaceSource {
 public:
  static constexpr std::size_t kSlots = 3;
  class Worker {
   public:
    virtual const draw::BuiltinFace* FileFor(draw::FaceRole role) noexcept = 0;
    virtual bool Extend(RuntimeFace& face, RuntimeSelection& selection, const RuntimeSelection& next,
                        std::uint16_t pixels, std::span<std::uint8_t> storage) noexcept = 0;

   protected:
    ~Worker() = default;
  };

  RunFaces(Worker& worker, std::span<RuntimeFace, kSlots> faces, std::span<std::uint8_t> storage) noexcept
      : worker_(worker), faces_(faces), storage_(storage) {}
  layout::BodyRange BodySizes(draw::FamilyId family) const noexcept override;
  draw::LineMetrics Metrics(draw::FaceRole role, std::uint16_t pixels) noexcept override;
  draw::FaceRole RoleAt(std::size_t slot) const noexcept { return selections_[slot].Role(); }
  std::optional<std::uint32_t> Handle(const draw::Glyph& glyph) noexcept;
  void Clear() noexcept { pinned_.fill(false); }
  draw::Face ForRun(draw::FaceRole role, std::uint16_t pixels, std::string_view text) noexcept override;

 private:
  std::array<bool, kSlots> pinned_{};
  std::array<std::uint32_t, kSlots> used_{};
  std::uint32_t clock_ = 0;
  Worker& worker_;
  std::span<RuntimeFace, kSlots> faces_;
  std::span<std::uint8_t> storage_;
  std::array<RuntimeSelection, kSlots> selections_{};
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
