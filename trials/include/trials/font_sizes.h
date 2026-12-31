#pragma once

#include <ft2build.h>  // IWYU pragma: keep (defines FT_FREETYPE_H)
#include FT_FREETYPE_H

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

#include "draw/font.h"
#include "draw/glyph_store.h"
#include "fonts/measurement.h"
#include "fonts/runtime_face.h"
#include "layout/face_setting.h"
#include "layout/reading_choices.h"

namespace bn::trials {

// One fixed selection for the host and X4 runtime.epub comparisons.
inline constexpr std::uint16_t kRuntimeSize = 31;
inline constexpr std::string_view kRuntimeSample = "abcdefghijklmnopqrstuvwxyz ATVW,. office flight waffle";

// A page can refer to several measured sizes of one font. Each slot
// identifies an immutable (font, size) selection until the page retires.
// The caller owns the slots and shares a single Work across them.
class RuntimeSizes final : public layout::ParagraphFace {
 public:
  // Pack the tables consecutively. If any size fails, discard the group
  // before attaching it to the viewer.
  [[nodiscard]] bool Measure(FT_Face font, const fonts::RuntimeSelection& selection, fonts::RuntimeFace::Work& work,
                             std::span<std::uint8_t> storage, std::span<const std::uint16_t> pixels,
                             fonts::ParagraphTimes* times = nullptr) noexcept;
  explicit RuntimeSizes(std::span<fonts::RuntimeFace> faces) noexcept : faces_(faces) {}
  draw::Face For(std::string_view text, std::uint16_t pixels) const noexcept override;
  std::optional<std::uint32_t> Handle(const draw::Glyph& glyph) const noexcept;
  fonts::PageGlyphs::Counts Totals() const noexcept;
  void Begin() noexcept;
  [[nodiscard]] bool Draw(FT_Face font, draw::GlyphStore& store, fonts::RuntimeFace::Work& work) noexcept;
  [[nodiscard]] bool Request(std::uint32_t handle, draw::GlyphStore& store) noexcept;
  std::span<const std::uint8_t> PictureAt(std::uint32_t handle) const noexcept;

 private:
  std::span<fonts::RuntimeFace> faces_;
};

// The three-size comparison keeps the same handles as the eager control.
// Only the order in which it packs the tables depends on the book.
class DemandSizes final : public layout::ParagraphFace {
 public:
  static constexpr std::size_t kSizes = 3;
  class Worker {
   public:
    virtual void MeasureSize(fonts::RuntimeFace& face, std::uint16_t pixels,
                             std::span<std::uint8_t> storage) noexcept = 0;

   protected:
    ~Worker() = default;
  };

  // Fixed controls use an explicit list. The adjustable trial derives
  // the same three CSS scales from each new body choice.
  DemandSizes(Worker& worker, const fonts::RuntimeSelection& selection, std::span<fonts::RuntimeFace, kSizes> faces,
              std::span<const std::uint16_t, kSizes> pixels, std::span<std::uint8_t> storage) noexcept
      : worker_(worker),
        selection_(selection),
        faces_(faces),
        pixels_{pixels[0], pixels[1], pixels[2]},
        storage_(storage) {}
  DemandSizes(Worker& worker, const fonts::RuntimeSelection& selection, std::span<fonts::RuntimeFace, kSizes> faces,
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
  const fonts::RuntimeSelection& selection_;
  std::span<fonts::RuntimeFace, kSizes> faces_;
  std::array<std::uint16_t, kSizes> pixels_{};
  std::span<std::uint8_t> storage_;
  mutable std::size_t used_ = 0;
  bool adjustable_ = false;
  mutable std::array<bool, kSizes> attempted_{};
};

}  // namespace bn::trials
