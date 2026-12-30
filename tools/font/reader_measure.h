#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string_view>

#include "draw/face_plan.h"
#include "draw/font.h"
#include "font/glyph.h"
#include "font/paragraph_trial.h"
#include "layout/face_measure.h"
#include "layout/paragraph_setter.h"

namespace bn::font_tool {

struct ParagraphTimes;

// Keep the layout tables for one plan and size across paragraphs. The
// drawing pass uses the installed image's glyph numbers, so check every
// input to line breaking against it.
class ReaderMeasure final : public layout::TextMeasure {
 public:
  struct Work {
    alignas(4) std::array<std::uint8_t, 8192> scratch{};
    ParagraphBuffers buffers;

    // Layout and drawing run separately. Reuse the kerning workspace
    // for packed pictures that exceed the paragraph trial's pixel buffer.
    void BindForDrawing(GlyphWork& glyph, Picture& picture) noexcept {
      buffers.Bind(glyph, picture);
      picture.bytes.Bind(scratch);
    }
  };

  // One fixed Latin sample for the read-only trial, shared with the
  // host builder. Include substitutions as well as individual letters.
  static constexpr std::uint16_t kSize = 30;
  static constexpr std::size_t kTableBytes = 2048;
  static constexpr std::string_view kSeedText =
      "abcdefghijklmnopqrstuvwxyz ABCDEFHIMNOPRSTVWY ,.-:;?‘’“”–— office flight";

  // The seed is a layout image followed by a checksum of the selection,
  // plan and image. Install it before the first paragraph. No file or
  // workspace is retained. Return the number of glyphs or zero on failure.
  static std::uint32_t SeedChecksum(const draw::FacePlan& plan, std::span<const std::uint8_t> tables) noexcept;
  [[nodiscard]] std::size_t Seed(std::span<const std::uint8_t> seed) noexcept;

  // The bound plan and its bytes outlive the trial and stay unchanged.
  explicit ReaderMeasure(const draw::FacePlan& plan, std::size_t heapPsramBytes = 0) noexcept;
  std::size_t Slots() const noexcept { return extra_ ? kMore + 1 : 1; }

  // The first condition that keeps this paragraph on the installed face.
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
  // After checking eligibility, try the resident tables before borrowing
  // the decoder workspace or opening FreeType. On a miss, Prepare needs
  // the plan's upright serif file. Work and the face can go away on return.
  [[nodiscard]] bool Reuse(std::string_view text, layout::FaceMeasure& installed) noexcept;
  [[nodiscard]] bool Prepare(FT_Face font, std::string_view text, Work& work, layout::FaceMeasure& installed,
                             ParagraphTimes* times = nullptr) noexcept;
  // Drop the selections after a worker error or for the uncached control.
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
    std::array<std::uint32_t, kTrialGlyphs> indices{};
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
