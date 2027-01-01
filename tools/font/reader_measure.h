#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string_view>

#include "draw/face_plan.h"
#include "draw/font.h"
#include "fonts/font_work.h"
#include "fonts/measurement.h"
#include "layout/face_measure.h"
#include "layout/paragraph_setter.h"

namespace bn::font_tool {

// Measures paragraphs with the faces of a plan (draw/face_plan.h), and compares
// each width with that of the installed raster face. If the two differ, it
// returns the installed face's width, because the drawing code uses the
// installed image's glyphs. Only the host's tools and tests use this class.
// docs/render-check.md describes the comparison.
//
// For each paragraph, call Check(). If the paragraph is eligible, call Reuse(),
// and if that returns false, Prepare(). Once one of them has returned true, the
// object can measure the paragraph. Both keep a reference to `installed`.
class ReaderMeasure final : public layout::TextMeasure {
 public:
  using Work = fonts::FontWork;
  // The size of every face, and the text of the seed: a face that the build
  // measures in advance, and that Seed() installs.
  static constexpr std::uint16_t kSize = 30;
  static constexpr std::size_t kTableBytes = fonts::kSeedTableBytes;
  static constexpr std::string_view kSeedText =
      "abcdefghijklmnopqrstuvwxyz ABCDEFHIMNOPRSTVWY ,.-:;?‘’“”–— office flight";

  // A seed is a face's tables, and then a checksum of the tables, the plan, and
  // kSeedText. Call Seed() before the first paragraph. It copies the seed, and
  // returns the number of glyphs, or 0 if the seed is not valid.
  static std::uint32_t SeedChecksum(const draw::FacePlan& plan, std::span<const std::uint8_t> tables) noexcept;
  [[nodiscard]] std::size_t Seed(std::span<const std::uint8_t> seed) noexcept;

  // `plan` and its font must outlast this object. If the heap has at least 2
  // MiB of PSRAM, the object keeps several selections of glyphs, and otherwise
  // one.
  explicit ReaderMeasure(const draw::FacePlan& plan, std::size_t heapPsramBytes = 0) noexcept;
  std::size_t Slots() const noexcept { return extra_ ? kMore + 1 : 1; }

  // The first reason that a paragraph has to use the installed face, or
  // kEligible.
  enum class Eligibility : std::uint8_t {
    kEligible,
    kEmpty,
    kFace,
    kSize,
    kStyle,
    kSmallCapitals,
    kSpacing,
    kOldstyleFigures,
    kCharacter
  };
  static Eligibility Check(const layout::FaceMeasure& installed, std::uint16_t style, std::string_view text) noexcept;
  static bool Eligible(const layout::FaceMeasure& installed, std::uint16_t style, std::string_view text) noexcept {
    return Check(installed, style, text) == Eligibility::kEligible;
  }
  // Reuse() looks for a kept selection that has all glyphs of the paragraph.
  // Prepare() measures the glyphs that are missing, and needs the plan's font
  // file, open in FreeType. The caller can free `font` and `work` when
  // Prepare() returns.
  [[nodiscard]] bool Reuse(std::string_view text, layout::FaceMeasure& installed) noexcept;
  [[nodiscard]] bool Prepare(FT_Face font, std::string_view text, Work& work, layout::FaceMeasure& installed,
                             fonts::ParagraphTimes* times = nullptr) noexcept;
  // Discards all selections.
  void Forget() noexcept;
  void Measure(std::string_view text, std::uint16_t style, std::span<const std::uint8_t> ends,
               std::span<std::uint16_t> widths, std::span<std::uint16_t> hyphens,
               std::span<std::uint16_t> lineEnds) noexcept override;
  std::uint16_t SpaceWidth(std::uint16_t style) noexcept override;

  std::size_t measured = 0;
  std::size_t checks = 0;
  std::size_t differences = 0;

 private:
  struct Selection {
    std::array<std::uint8_t, kTableBytes> tables{};
    std::array<std::uint32_t, fonts::kSelectionLimit> indices{};
    std::size_t count = 0;
    draw::FontImage image;
    std::span<const std::uint32_t> Indices() const noexcept { return std::span(indices).first(count); }
  };
  static constexpr std::size_t kMore = 7;
  Selection& At(std::size_t slot) noexcept { return slot == 0 ? first_ : extra_[slot - 1]; }
  void Use(std::size_t slot, layout::FaceMeasure& installed) noexcept;

  const draw::FacePlan& plan_;
  Selection first_;
  std::unique_ptr<Selection[]> extra_;
  std::size_t active_ = 0;
  layout::FaceMeasure runtime_;
  layout::FaceMeasure* installed_ = nullptr;
};

}  // namespace bn::font_tool
