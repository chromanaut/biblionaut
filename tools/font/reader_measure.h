#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "draw/face_plan.h"
#include "draw/font.h"
#include "font/paragraph_trial.h"
#include "layout/face_measure.h"
#include "layout/paragraph_setter.h"

namespace bn::font_tool {

// One paragraph of the experimental reader. Keep only its tables while
// the pager breaks lines. The drawing pass uses the original image's
// glyph numbers, so check every input to line breaking against it.
class ReaderMeasure final : public layout::TextMeasure {
 public:
  struct Work {
    alignas(4) std::array<std::uint8_t, 8192> scratch{};
    ParagraphBuffers buffers;
  };

  static bool Eligible(const layout::FaceMeasure& installed, std::uint16_t style, std::string_view text) noexcept;
  // The caller checks eligibility and supplies the same upright serif
  // file as the plan. Work and the open face can go away on return.
  bool Prepare(FT_Face font, const draw::FacePlan& plan, std::string_view text, Work& work,
               layout::FaceMeasure& installed) noexcept;
  void Measure(std::string_view text, std::uint16_t style, std::span<const std::uint8_t> ends,
               std::span<std::uint16_t> widths, std::span<std::uint16_t> hyphens,
               std::span<std::uint16_t> lineEnds) noexcept override;
  std::uint16_t SpaceWidth(std::uint16_t style) noexcept override;

  std::size_t measured = 0;
  std::size_t checks = 0;
  std::size_t differences = 0;

 private:
  std::array<std::uint8_t, 2048> tables_{};
  draw::FontImage image_;
  layout::FaceMeasure runtime_;
  layout::FaceMeasure* installed_ = nullptr;
};

}  // namespace bn::font_tool
