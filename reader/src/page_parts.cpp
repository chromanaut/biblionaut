#include "reader/page_parts.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string_view>

#include "reader/shapes.h"

namespace bn::reader {
namespace {

using Align = ScreenText::Align;
using Room = ScreenText::Room;

// The words of a title bar and of a foot.
constexpr std::string_view kBackLabel = "Back";
constexpr std::string_view kEarlierLabel = "\xE2\x80\xB9 Previous";
constexpr std::string_view kLaterLabel = "Next \xE2\x80\xBA";

// The height of a row's lines of text.
std::int32_t TextHeight(const PageLook& look, const PageRow& row) noexcept {
  return row.HasTwoLines() ? 2 * look.text : look.text;
}

// The height of everything in a row between the spaces above and below.
std::int32_t ContentHeight(const PageLook& look, const PageRow& row) noexcept {
  return TextHeight(look, row) + (row.Slider() != nullptr ? look.aboveKnob + look.knobHeight : 0);
}

}  // namespace

TitleBarPlaces::TitleBarPlaces(const PageLook& look, std::int32_t lines) noexcept
    : titleTop(look.aboveTitle),
      backTop(titleTop + look.styles.title.baseline - look.styles.plain.baseline),
      lineTop(titleTop + (lines * look.title) + look.belowTitle),
      bottom(lineTop + look.thick) {}

RowPlaces::RowPlaces(const PageLook& look, const PageRow& row, std::int32_t rowTop) noexcept
    : top(rowTop),
      // The value is in the middle of the row's lines, and so is a label with
      // no second line under it.
      labelTop(top + look.rowPad + (row.second.empty() ? (TextHeight(look, row) - look.text) / 2 : 0)),
      secondTop(top + look.rowPad + look.text),
      valueTop(top + look.rowPad + ((TextHeight(look, row) - look.text) / 2)),
      knobTop(top + look.rowPad + TextHeight(look, row) + look.aboveKnob),
      contentTop(top + look.rowPad),
      contentHeight(ContentHeight(look, row)),
      lineTop(contentTop + contentHeight + look.rowPad),
      bottom(lineTop + look.thin) {}

SliderPlaces::SliderPlaces(const PageLook& look, const Control& control, ScreenText::Room across, std::int32_t knobTop,
                           bool steps) noexcept
    : hasSteps(steps && across.right - across.left >= (2 * (look.stepWidth + look.besideStep)) + look.leastTrack),
      stepReach(hasSteps ? look.knobHalf + (look.besideStep / 2) : 0) {
  const std::int32_t middle = knobTop + (look.knobHeight / 2);
  const std::int32_t stepTop = middle - (look.stepHeight / 2);
  minus = {.left = across.left, .top = stepTop, .width = look.stepWidth, .height = look.stepHeight};
  plus = {.left = across.right - look.stepWidth, .top = stepTop, .width = look.stepWidth, .height = look.stepHeight};
  // The knob stays within the track, so its middle stops half its width short
  // of the track's ends.
  const std::int32_t beside = hasSteps ? look.stepWidth + look.besideStep : 0;
  const std::int32_t left = across.left + beside;
  const std::int32_t right = across.right - beside;
  from = left + look.knobHalf;
  to = std::max<std::int32_t>(right - look.knobHalf, from + 1);
  const std::int32_t most = std::max<std::int32_t>(control.most, 1);
  const std::int32_t value = std::clamp<std::int32_t>(control.value, 0, most);
  const std::int32_t at = from + static_cast<std::int32_t>((std::int64_t{to - from} * value) / most);
  track = {.left = left, .top = middle - (look.thin / 2), .width = right - left, .height = look.thin};
  filled = {.left = left, .top = middle - (look.filled / 2), .width = at - left, .height = look.filled};
  knob = {.left = at - look.knobHalf, .top = knobTop, .width = 2 * look.knobHalf, .height = look.knobHeight};
}

FootPlaces::FootPlaces(const PageLook& look, std::int32_t bottom, bool touch) noexcept {
  // Higher for a finger, which taps it.
  const std::int32_t pad = touch ? look.touchFootPad : look.footPad;
  textTop = bottom - pad - look.text;
  top = textTop - pad - look.thin;
}

HintPlaces::HintPlaces(const PageLook& look) noexcept
    : top(look.height - look.thick - look.text - (2 * look.hintPad)), textTop(top + look.thick + look.hintPad) {}

std::int32_t PageParts::PlaceTitleBar(std::string_view title, bool back) noexcept {
  const TitleBarPlaces places(look_);
  Room room = look_.across.InBand(panel_, places.titleTop, look_.title);
  if (back) {
    const Room backRoom = look_.across.InBand(panel_, places.backTop, look_.text);
    const Room word = text_.Place(panel_, kBackLabel, look_.styles.plain, backRoom, places.backTop, Align::kRight);
    panel_.PlaceInk({.left = word.left,
                     .top = places.backTop + look_.styles.plain.baseline + look_.belowBack,
                     .width = word.right - word.left,
                     .height = look_.thin});
    room.right = std::max<std::int32_t>(word.left - look_.besideBack, room.left);
  }
  text_.PlaceShortened(panel_, title, look_.styles.title, room, places.titleTop);
  PlaceLineAcross(panel_, places.lineTop, look_.thick);
  return places.bottom;
}

std::int32_t PageParts::PlaceTitleLines(std::string_view title, std::int32_t bottom) noexcept {
  const TitleBarPlaces places(
      look_, text_.PlaceLines(panel_, title, look_.styles.title, look_.across, look_.aboveTitle, bottom));
  PlaceLineAcross(panel_, places.lineTop, look_.thick);
  return places.bottom;
}

RowSpots::Row PageParts::PlaceRow(const PageRow& row, std::int32_t top, bool marked, bool steps) noexcept {
  const RowPlaces places(look_, row, top);
  RowSpots::Row spot{.top = static_cast<std::int16_t>(places.top), .bottom = static_cast<std::int16_t>(places.bottom)};
  const Room across = look_.across.InBand(panel_, places.contentTop, places.contentHeight);
  // The value at the right, and the label in the room before it.
  Room room = across;
  if (!row.value.empty()) {
    const Room value = text_.Place(panel_, row.value, look_.styles.plain, across, places.valueTop, Align::kRight);
    room.right = std::max<std::int32_t>(value.left - look_.besideValue, room.left);
  }
  room.left += static_cast<std::int32_t>(std::min(row.indent, PageRow::kMostIndent)) * look_.indent;
  text_.PlaceShortened(panel_, row.label, row.bold ? look_.styles.bold : look_.styles.plain, room, places.labelTop);
  if (!row.second.empty()) {
    // Only a row that needs the italic asks for it, so that a menu without one
    // holds no face for it. Its baseline is where the regular's would be.
    const ScreenText::Style style =
        row.secondItalic
            ? text_.StyleAt(look_.styles.textSize, ScreenText::Weight::kRegular, ScreenText::Slant::kItalic)
            : look_.styles.plain;
    text_.PlaceShortened(panel_, row.second, style, room,
                         places.secondTop + look_.styles.plain.baseline - style.baseline);
  }
  if (const Control* control = row.Slider(); control != nullptr) {
    const SliderPlaces slider(look_, *control, across, places.knobTop, steps);
    PlaceSlider(slider);
    spot.from = static_cast<std::int16_t>(slider.from);
    spot.to = static_cast<std::int16_t>(slider.to);
    spot.buttonGap = static_cast<std::int16_t>(slider.stepReach);
  }
  PlaceLineAcross(panel_, places.lineTop, look_.thin, PageLook::kRowLineInk);
  if (marked) {
    // The outline covers the line above the row, as it does the one below it,
    // so that neither makes it look thicker there.
    const std::int32_t above = places.top - look_.thin;
    PlaceOutline(panel_, {.left = 0, .top = above, .width = look_.width, .height = places.bottom - above}, look_.thick);
  }
  return spot;
}

void PageParts::PlaceSlider(const SliderPlaces& slider) noexcept {
  if (slider.hasSteps) {
    for (const GlyphPanel::Area& box : {slider.minus, slider.plus}) {
      PlaceOutline(panel_, box, look_.thin);
    }
    const auto across = [](const GlyphPanel::Area& box) { return box.left + (box.width / 2); };
    const std::int32_t down = slider.minus.top + (slider.minus.height / 2);
    PlaceMinus(panel_, across(slider.minus), down, look_.signArm, look_.signHalf);
    PlacePlus(panel_, across(slider.plus), down, look_.signArm, look_.signHalf);
  }
  panel_.PlaceInk(slider.track);
  panel_.PlaceInk(slider.filled);
  panel_.PlaceInk(slider.knob);
}

std::int32_t PageParts::PlaceFoot(const PageFoot& foot, std::int32_t bottom) noexcept {
  const FootPlaces places(look_, bottom, foot.touch);
  const ScreenText::Style& style = look_.styles.plain;
  PlaceLineAcross(panel_, places.top, look_.thin);
  const Room room = look_.across.InBand(panel_, places.textTop, look_.text);
  std::array<char, 56> which{};
  if (!foot.touch) {
    std::snprintf(which.data(), which.size(), "Page %zu of %zu", foot.number + 1, foot.pages);
    text_.Place(panel_, which.data(), style, room, places.textTop);
    return places.top;
  }
  Room between = room;
  if (foot.HasEarlier()) {
    between.left = text_.Place(panel_, kEarlierLabel, style, room, places.textTop).right + look_.besideFootText;
  }
  if (foot.HasLater()) {
    between.right =
        text_.Place(panel_, kLaterLabel, style, room, places.textTop, Align::kRight).left - look_.besideFootText;
  }
  std::snprintf(which.data(), which.size(), "%zu of %zu", foot.number + 1, foot.pages);
  const Room middle = between.Middle(look_.width);
  if (text_.Width(which.data(), style) <= middle.right - middle.left) {
    text_.Place(panel_, which.data(), style, middle, places.textTop, Align::kCenter);
  }
  return places.top;
}

std::int32_t PageParts::PlaceHints(const ButtonHints& hints) noexcept {
  const HintPlaces places(look_);
  const Room safe = Room{.left = 0, .right = look_.width}.InBand(panel_, places.textTop, look_.text);
  PlaceLineAcross(panel_, places.top, look_.thick);
  const auto column = [this, &hints](std::size_t which) {
    return static_cast<std::int32_t>((static_cast<std::size_t>(look_.width) * which) / hints.size());
  };
  for (std::size_t button = 0; button < hints.size(); ++button) {
    const Room room{.left = column(button), .right = column(button + 1)};
    if (button > 0) {
      panel_.PlaceInk({.left = room.left, .top = places.top, .width = look_.thin, .height = look_.height - places.top},
                      PageLook::kHintLineInk);
    }
    const Room label{.left = std::max(room.left, safe.left), .right = std::min(room.right, safe.right)};
    text_.PlaceShortened(panel_, hints[button], look_.styles.plain, label, places.textTop, Align::kCenter);
  }
  return places.top;
}

}  // namespace bn::reader
