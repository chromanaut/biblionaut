#include "ui/page_parts.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <string_view>

#include "ui/shapes.h"

namespace bn::ui {
namespace {

using Align = ScreenText::Align;
using Room = ScreenText::Room;

// The words of a foot.
constexpr std::string_view kEarlierLabel = "\xE2\x80\xB9 Previous";
constexpr std::string_view kLaterLabel = "Next \xE2\x80\xBA";
// The mark of a row that opens a list or a page: U+203A.
constexpr std::string_view kOpensMark = "\xE2\x80\xBA";

// The height of the room for a row's lines of text, and of that with the row's
// bar.
std::int32_t TextHeight(const PageLook& look, const PageRow& row) noexcept { return row.RoomLines() * look.text; }
std::int32_t BarredHeight(const PageLook& look, const PageRow& row) noexcept {
  return TextHeight(look, row) + (row.bar ? look.aboveBar + look.barHeight : 0);
}

// The height of everything in a row between the spaces above and below.
std::int32_t ContentHeight(const PageLook& look, const PageRow& row) noexcept {
  return BarredHeight(look, row) + (row.Slider() != nullptr ? look.aboveKnob + look.knobHeight : 0);
}

// The height of a row, with the line under it.
std::int32_t RowHeight(const PageLook& look, const PageRow& row) noexcept {
  const std::int32_t height = ContentHeight(look, row) + (2 * look.rowPad) + look.thin;
  return row.touch ? std::max(height, look.touchRow) : height;
}

// The column `which` of the `count` that a page `pageWidth` wide is divided
// into.
Room Column(std::int32_t pageWidth, std::size_t which, std::size_t count) noexcept {
  const auto left = [pageWidth, count](std::size_t column) {
    return static_cast<std::int32_t>((static_cast<std::size_t>(pageWidth) * column) / count);
  };
  return {.left = left(which), .right = left(which + 1)};
}

// The touch area of `part`, as wide as `across` and from `top` to `bottom`.
PartSpots::Area AreaOf(PartSpots::Part part, std::size_t which, Room across, std::int32_t top,
                       std::int32_t bottom) noexcept {
  return {.part = part,
          .which = static_cast<std::uint8_t>(which),
          .left = static_cast<std::int16_t>(across.left),
          .top = static_cast<std::int16_t>(top),
          .right = static_cast<std::int16_t>(across.right),
          .bottom = static_cast<std::int16_t>(bottom)};
}

GlyphPanel::Area AreaOf(RowPictureSize size, std::int32_t left, std::int32_t top) noexcept {
  return {.left = left, .top = top, .width = size.width, .height = size.height};
}

// The area of a picture `size` large in the middle of `room`, or all of the room
// for one that is not ready.
GlyphPanel::Area MiddleOf(const GlyphPanel::Area& room, RowPictureSize size) noexcept {
  return size.Empty()
             ? room
             : AreaOf(size, room.left + ((room.width - size.width) / 2), room.top + ((room.height - size.height) / 2));
}

}  // namespace

TabPlaces::TabPlaces(const PageLook& look) noexcept
    : textTop(look.tabPad), lineTop(textTop + look.text + look.tabPad), bottom(lineTop + look.thick) {}

TitlePlaces TitlePlaces::OfBar(const PageLook& look, std::int32_t top, std::int32_t lines) noexcept {
  const std::int32_t textTop = top + look.aboveTitle;
  const std::int32_t lineTop = textTop + (lines * look.title) + look.belowTitle;
  return {.top = top,
          .textTop = textTop,
          .detailTop = textTop + look.styles.title.baseline - look.styles.plain.baseline,
          .lineTop = lineTop,
          .bottom = lineTop + look.thick};
}

TitlePlaces TitlePlaces::OfHeading(const PageLook& look, std::int32_t top, bool inverted) noexcept {
  const std::int32_t textTop = top + (inverted ? look.belowHeading : look.aboveHeading);
  const std::int32_t lineTop = textTop + look.text + look.belowHeading;
  return {.top = top,
          .textTop = textTop,
          .detailTop = textTop + look.styles.bold.baseline - look.styles.plain.baseline,
          .lineTop = lineTop,
          .bottom = lineTop + look.thin};
}

RowPlaces::RowPlaces(const PageLook& look, const PageRow& row, std::int32_t rowTop) noexcept
    : top(rowTop),
      bottom(top + RowHeight(look, row)),
      lineTop(bottom - look.thin),
      contentHeight(ContentHeight(look, row)),
      contentTop(top + ((lineTop - top - contentHeight) / 2)),
      // The row's lines are in the middle of the room for them, and so is the
      // value.
      labelTop(contentTop + (((row.RoomLines() - row.TextLines()) * look.text) / 2)),
      secondTop(labelTop + look.text),
      thirdTop(row.second.empty() ? secondTop : secondTop + look.text),
      valueTop(contentTop + ((TextHeight(look, row) - look.text) / 2)),
      barTop(contentTop + TextHeight(look, row) + look.aboveBar),
      knobTop(contentTop + BarredHeight(look, row) + look.aboveKnob) {}

BarPlaces::BarPlaces(const PageLook& look, std::uint8_t percent, ScreenText::Room across, std::int32_t top) noexcept {
  const std::int32_t width = across.right - across.left;
  const std::int32_t black = (width * std::min<std::int32_t>(percent, 100)) / 100;
  filled = {.left = across.left, .top = top, .width = black, .height = look.barHeight};
  rest = {.left = across.left + black, .top = top, .width = width - black, .height = look.barHeight};
}

RowPictureSize PicturePlaces::RoomIn(const PageLook& look, const PageRow& row) noexcept {
  constexpr std::int32_t kLargest = std::numeric_limits<std::uint8_t>::max();
  const std::int32_t height = std::min(ContentHeight(look, row), kLargest);
  return {.width = static_cast<std::uint8_t>((height * PageLook::kPictureWide) / PageLook::kPictureHigh),
          .height = static_cast<std::uint8_t>(height)};
}

PicturePlaces::PicturePlaces(const PageLook& look, const PageRow& row, std::int32_t left, std::int32_t top) noexcept
    : room(AreaOf(RoomIn(look, row), left, top)),
      picture(MiddleOf(room, row.picture ? row.picture->size : RowPictureSize{})),
      textLeft(left + room.width + look.besidePicture) {}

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

std::int32_t PageParts::PlaceTabs(const PageTabs& tabs, PartSpots& spots) noexcept {
  const TabPlaces places(look_);
  PlaceLineAcross(panel_, places.lineTop, look_.thick);
  const std::size_t count = std::min(tabs.names.size(), PartSpots::kMostTabs);
  for (std::size_t tab = 0; tab < count; ++tab) {
    const bool shown = tab == tabs.shown;
    const ScreenText::Style& style = shown ? look_.styles.bold : look_.styles.plain;
    const Room column = Column(look_.width, tab, count);
    // Every name is on the same baseline.
    PlaceInColumn(tabs.names[tab], style,
                  {.left = column.left + look_.besideTab, .right = column.right - look_.besideTab},
                  places.textTop + look_.styles.plain.baseline - style.baseline);
    if (shown && tabs.marked) {
      // Black for now, and so white once the tab is inverted.
      const std::int32_t inset = 2 * look_.thick;
      PlaceOutline(panel_,
                   {.left = column.left + inset,
                    .top = inset,
                    .width = column.right - column.left - (2 * inset),
                    .height = places.lineTop - (2 * inset)},
                   look_.thick);
    }
    if (shown) {
      panel_.Invert({.left = column.left, .top = 0, .width = column.right - column.left, .height = places.lineTop});
    }
    spots.Add(AreaOf(PartSpots::Part::kTab, tab, column, 0, places.bottom));
  }
  return places.bottom;
}

std::int32_t PageParts::PlaceTitleBar(const PageTitle& title, std::int32_t top, PartSpots& spots) noexcept {
  const TitlePlaces places = TitlePlaces::OfBar(look_, top);
  PlaceTitle(title, look_.styles.title, places, spots);
  PlaceLineAcross(panel_, places.lineTop, look_.thick);
  return places.bottom;
}

std::int32_t PageParts::PlaceHeading(const PageTitle& title, bool inverted, std::int32_t top,
                                     PartSpots& spots) noexcept {
  const TitlePlaces places = TitlePlaces::OfHeading(look_, top, inverted);
  PlaceTitle(title, look_.styles.bold, places, spots);
  if (inverted) {
    panel_.Invert({.left = 0, .top = places.top, .width = look_.width, .height = places.lineTop - places.top});
  }
  PlaceLineAcross(panel_, places.lineTop, look_.thin);
  return places.bottom;
}

void PageParts::PlaceTitle(const PageTitle& title, const ScreenText::Style& style, const TitlePlaces& places,
                           PartSpots& spots) noexcept {
  Room room = look_.across.InBand(panel_, places.textTop, style.lineHeight);
  const PageDetail& detail = title.detail;
  if (!detail.text.empty()) {
    const Room across = look_.across.InBand(panel_, places.detailTop, look_.text);
    const Room word = text_.Place(panel_, detail.text, look_.styles.plain, across, places.detailTop, Align::kRight);
    // A finger acts on it anywhere in the right half, or as far to the left as
    // a longer one reaches.
    const Room touched{.left = std::min(look_.width / 2, word.left), .right = look_.width};
    if (detail.part != PartSpots::Part::kNothing &&
        spots.Add(AreaOf(detail.part, detail.which, touched, places.top, places.bottom))) {
      panel_.PlaceInk({.left = word.left,
                       .top = places.detailTop + look_.styles.plain.baseline + look_.belowDetail,
                       .width = word.right - word.left,
                       .height = look_.thin});
    }
    room.right = std::max<std::int32_t>(word.left - look_.besideDetail, room.left);
  }
  text_.PlaceShortened(panel_, title.text, style, room, places.textTop);
}

std::int32_t PageParts::PlaceTitleLines(std::string_view title, std::int32_t top, std::int32_t bottom) noexcept {
  const std::int32_t lines =
      text_.PlaceLines(panel_, title, look_.styles.title, look_.across, top + look_.aboveTitle, bottom);
  const TitlePlaces places = TitlePlaces::OfBar(look_, top, lines);
  PlaceLineAcross(panel_, places.lineTop, look_.thick);
  return places.bottom;
}

std::int32_t PageParts::PlaceRow(const PageRow& row, std::int32_t top, bool marked, bool steps,
                                 PartSpots& spots) noexcept {
  const RowPlaces places(look_, row, top);
  PartSpots::Row spot{.top = static_cast<std::int16_t>(places.top), .bottom = static_cast<std::int16_t>(places.bottom)};
  const Room across = look_.across.InBand(panel_, places.contentTop, places.contentHeight);
  // The mark at the right, the value before it, and the label in the room before
  // both.
  const ScreenText::Style& labelStyle = row.bold ? look_.styles.bold : look_.styles.plain;
  Room room = across;
  room.left += static_cast<std::int32_t>(std::min(row.indent, PageRow::kMostIndent)) * look_.indent;
  if (row.opens) {
    const Room mark = text_.Place(panel_, kOpensMark, look_.styles.plain, room, places.valueTop, Align::kRight);
    room.right = std::max(mark.left - (row.value.empty() ? look_.besideValue : look_.besideOpens), room.left);
  }
  if (!row.value.empty()) {
    // A value longer than half of the room is cut short where the label would
    // otherwise be, and leaves the label half of the room at the most.
    const std::int32_t middle = room.left + ((room.right - room.left) / 2);
    Room valueRoom{.left = middle, .right = room.right};
    if (text_.Width(row.value, look_.styles.plain) > valueRoom.right - valueRoom.left) {
      valueRoom.left = std::min(middle, room.left + text_.Width(row.label, labelStyle) + look_.besideValue);
    }
    const Room value =
        text_.PlaceShortened(panel_, row.value, look_.styles.plain, valueRoom, places.valueTop, Align::kRight);
    room.right = std::max(value.left - look_.besideValue, room.left);
  }
  if (row.picture) {
    const PicturePlaces picture(look_, row, room.left, places.contentTop);
    const RowPictureSize size = row.picture->size;
    if (!size.Empty()) {
      panel_.PlaceBitmap(row.picture->at, size.width, size.height, picture.picture.left, picture.picture.top);
    }
    if (!row.picture->blank) {
      // Around a picture too, whose own edges may be as white as the page.
      PlaceOutline(panel_, picture.picture, look_.thin, PageLook::kFrameInk);
    }
    room.left = std::min(picture.textLeft, room.right);
  }
  text_.PlaceShortened(panel_, row.label, labelStyle, room, places.labelTop);
  if (row.TextLines() > 1) {
    // Only a row that needs the italic asks for it, so that a menu without one
    // holds no face for it. Its baseline is where the regular's would be.
    const ScreenText::Style style =
        row.secondItalic
            ? text_.StyleAt(look_.styles.textSize, ScreenText::Weight::kRegular, ScreenText::Slant::kItalic)
            : look_.styles.plain;
    const std::int32_t up = look_.styles.plain.baseline - style.baseline;
    text_.PlaceShortened(panel_, row.second, style, room, places.secondTop + up);
    text_.PlaceShortened(panel_, row.third, style, room, places.thirdTop + up);
  }
  if (row.bar && row.percent) {
    const BarPlaces bar(look_, *row.percent, room, places.barTop);
    panel_.PlaceInk(bar.filled);
    panel_.PlaceInk(bar.rest, PageLook::kBarRestInk);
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
  spots.rows[spots.count++] = spot;
  return places.bottom;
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

std::int32_t PageParts::PlaceFoot(const PageFoot& foot, std::int32_t bottom, PartSpots& spots) noexcept {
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
  // A finger turns the page on the half of the foot that has the word.
  using Part = PartSpots::Part;
  Room between = room;
  if (foot.HasEarlier()) {
    spots.Add(AreaOf(Part::kEarlier, 0, Column(look_.width, 0, 2), places.top, bottom));
    between.left = text_.Place(panel_, kEarlierLabel, style, room, places.textTop).right + look_.besideFootText;
  }
  if (foot.HasLater()) {
    spots.Add(AreaOf(Part::kLater, 0, Column(look_.width, 1, 2), places.top, bottom));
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
  PlaceLineAcross(panel_, places.top, look_.thick);
  for (std::size_t button = 0; button < hints.size(); ++button) {
    const Room room = Column(look_.width, button, hints.size());
    if (button > 0) {
      panel_.PlaceInk({.left = room.left, .top = places.top, .width = look_.thin, .height = look_.height - places.top},
                      PageLook::kHintLineInk);
    }
    PlaceInColumn(hints[button], look_.styles.plain, room, places.textTop);
  }
  return places.top;
}

void PageParts::PlaceInColumn(std::string_view text, const ScreenText::Style& style, Room column,
                              std::int32_t top) noexcept {
  const Room safe = Room{.left = 0, .right = look_.width}.InBand(panel_, top, look_.text);
  const Room room{.left = std::max(column.left, safe.left), .right = std::min(column.right, safe.right)};
  text_.PlaceShortened(panel_, text, style, room, top, Align::kCenter);
}

}  // namespace bn::ui
