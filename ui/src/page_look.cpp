#include "ui/page_look.h"

#include <algorithm>
#include <cstdint>

namespace bn::ui {

namespace {

PageLook::Styles StylesFor(std::int32_t pageWidth, ScreenText& screenText) noexcept {
  const auto size = [pageWidth](std::int32_t thousandths) {
    return static_cast<std::uint16_t>(((pageWidth * thousandths) + 500) / 1000);
  };
  const std::uint16_t textSize = size(PageLook::kTextSize);
  return {.title = screenText.StyleAt(size(PageLook::kTitleSize), ScreenText::Weight::kBold),
          .plain = screenText.StyleAt(textSize, ScreenText::Weight::kRegular),
          .bold = screenText.StyleAt(textSize, ScreenText::Weight::kBold),
          .textSize = textSize};
}

ScreenText::Room RoomBetween(std::int32_t inset, std::int32_t pageWidth) noexcept {
  return {.left = inset, .right = pageWidth - inset};
}

}  // namespace

PageLook::PageLook(const GlyphPanel& panel, ScreenText& screenText, std::uint16_t margin) noexcept
    : PageLook(StylesFor(panel.PageWidth(), screenText), panel.PageWidth(), panel.PageHeight(), margin) {}

PageLook::PageLook(const Styles& pageStyles, std::int32_t pageWidth, std::int32_t pageHeight,
                   std::uint16_t margin) noexcept
    : styles(pageStyles),
      width(pageWidth),
      height(pageHeight),
      text(pageStyles.plain.lineHeight),
      title(pageStyles.title.lineHeight),
      across(RoomBetween(std::max<std::int32_t>(margin, (text * 2) / 3), width)),
      thin(std::clamp<std::int32_t>(text / 15, 1, 4)),
      thick(std::clamp<std::int32_t>(text / 10, 2, 6)),
      footSpace((text * 2) / 5),
      tabPad(text / 2),
      besideTab(text / 4),
      aboveTitle(title / 2),
      belowTitle((title * 2) / 5),
      aboveHeading(text / 2),
      belowHeading((text * 2) / 5),
      besideDetail(text),
      belowDetail(2 * thin),
      rowPad((text * 2) / 5),
      // About a third higher than a row of one line for buttons, so that it is
      // easy to tap. Higher rows would leave space for fewer of them on a page.
      touchRow((text * 12) / 5),
      besideValue(text / 2),
      besideOpens(text / 4),
      indent(text / 2),
      switchWidth((text * 3) / 2),
      switchHeight((text * 3) / 4),
      aroundKnob(2 * thin),
      aboveBar(text / 5),
      barHeight(text / 6),
      besidePicture(text / 2),
      aboveKnob(text / 3),
      knobHeight((text * 2) / 3),
      knobHalf(text / 4),
      filled(3 * thin),
      stepWidth((text * 4) / 3),
      stepHeight(text),
      besideStep(text / 2),
      signArm(stepHeight / 4),
      signHalf(thin),
      leastTrack(text),
      footPad(text / 5),
      touchFootPad((text * 2) / 3),
      besideFootText(text),
      hintPad(text / 5),
      aboveNoteText(text),
      aboveSample(text),
      aboveBandText(text / 2) {}

}  // namespace bn::ui
