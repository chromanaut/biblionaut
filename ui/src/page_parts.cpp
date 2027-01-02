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

// The labels in a foot.
constexpr std::string_view kEarlierLabel = "\xE2\x80\xB9 Previous";
constexpr std::string_view kLaterLabel = "Next \xE2\x80\xBA";
// The mark of a row that opens a list or a page: U+203A.
constexpr std::string_view kOpensMark = "\xE2\x80\xBA";

// Returns the height of the space for a row's lines of text, and the same
// height with the row's bar.
std::int32_t TextHeight(const PageLook& look, const PageRow& row) noexcept { return row.RoomLines() * look.text; }
std::int32_t BarredHeight(const PageLook& look, const PageRow& row) noexcept {
  return TextHeight(look, row) + (row.bar ? look.aboveBar + look.barHeight : 0);
}

// Returns the height of everything in a row between the spaces above and below.
std::int32_t ContentHeight(const PageLook& look, const PageRow& row) noexcept {
  return BarredHeight(look, row) + (row.Slider() != nullptr ? look.aboveKnob + look.knobHeight : 0);
}

// Returns the height of a row, with the line below it.
std::int32_t RowHeight(const PageLook& look, const PageRow& row) noexcept {
  const std::int32_t height = ContentHeight(look, row) + (2 * look.rowPad) + look.thin;
  return row.touch ? std::max(height, row.tall ? 2 * look.touchRow : look.touchRow) : height;
}

// Returns column `which` of a page divided into `count` equal columns.
Room Column(std::int32_t pageWidth, std::size_t which, std::size_t count) noexcept {
  const auto left = [pageWidth, count](std::size_t column) {
    return static_cast<std::int32_t>((static_cast<std::size_t>(pageWidth) * column) / count);
  };
  return {.left = left(which), .right = left(which + 1)};
}

// Returns the touch area of `part`, as wide as `across`.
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

// Returns the area of a picture of `size` in the middle of `room`, or `room` if
// the picture is not ready.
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
      // The text lines and the value are both in the middle of the space for
      // RoomLines() lines.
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

SwitchPlaces::SwitchPlaces(const PageLook& look, bool on, std::int32_t right, std::int32_t textTop) noexcept
    : track{.left = right - look.switchWidth,
            .top = textTop + ((look.text - look.switchHeight) / 2),
            .width = look.switchWidth,
            .height = look.switchHeight},
      touchLeft(track.left - look.text) {
  const std::int32_t side = look.switchHeight - (2 * look.aroundKnob);
  knob = {.left = on ? right - look.aroundKnob - side : track.left + look.aroundKnob,
          .top = track.top + look.aroundKnob,
          .width = side,
          .height = side};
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
  // The whole knob stays within the track, so its middle stays half the knob's
  // width away from the ends.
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
    // Put the bold name on the same baseline as the others.
    PlaceInColumn(tabs.names[tab], style,
                  {.left = column.left + look_.besideTab, .right = column.right - look_.besideTab},
                  places.textTop + look_.styles.plain.baseline - style.baseline);
    if (shown && tabs.marked) {
      // The outline is white after Invert() below.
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
  const Room across = look_.across.InBand(panel_, places.detailTop, look_.text);
  const bool hasBefore = !title.before.text.empty();
  if (hasBefore) {
    const Room word = text_.Place(panel_, title.before.text, look_.styles.plain, across, places.detailTop);
    PlaceTouch(title.before, word, {.left = 0, .right = std::max(look_.width / 2, word.right)}, places, spots);
    room.left = std::min<std::int32_t>(word.right + look_.besideDetail, room.right);
  }
  if (!title.detail.text.empty()) {
    const Room word =
        text_.Place(panel_, title.detail.text, look_.styles.plain, across, places.detailTop, Align::kRight);
    // The touch area is the right half of the part, or more if the detail is
    // wider. Beside Back, it is only the word, because the two lead to different
    // places.
    const std::int32_t left = hasBefore ? word.left - look_.besideDetail : std::min(look_.width / 2, word.left);
    PlaceTouch(title.detail, word, {.left = left, .right = look_.width}, places, spots);
    room.right = std::max<std::int32_t>(word.left - look_.besideDetail, room.left);
  }
  if (hasBefore) {
    const Room middle = room.Middle(look_.width);
    if (text_.Width(title.text, style) <= middle.right - middle.left) {
      text_.Place(panel_, title.text, style, middle, places.textTop, Align::kCenter);
      return;
    }
  }
  text_.PlaceShortened(panel_, title.text, style, room, places.textTop);
}

void PageParts::PlaceTouch(const PageDetail& detail, Room word, Room touched, const TitlePlaces& places,
                           PartSpots& spots) noexcept {
  if (detail.part != PartSpots::Part::kNothing &&
      spots.Add(AreaOf(detail.part, detail.which, touched, places.top, places.bottom))) {
    panel_.PlaceInk({.left = word.left,
                     .top = places.detailTop + look_.styles.plain.baseline + look_.belowDetail,
                     .width = word.right - word.left,
                     .height = look_.thin});
  }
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
  // From here on, `room` is the space that is left for the label. The switch,
  // the mark, and the value shorten it from the right, and the picture from the
  // left.
  const ScreenText::Style& labelStyle = row.bold ? look_.styles.bold : look_.styles.plain;
  Room room = across;
  room.left += static_cast<std::int32_t>(std::min(row.indent, PageRow::kMostIndent)) * look_.indent;
  if (row.switchOn) {
    const SwitchPlaces toggle(look_, *row.switchOn, room.right, places.valueTop);
    PlaceSwitch(toggle, *row.switchOn);
    std::int32_t left = toggle.track.left;
    const Room touched{.left = toggle.touchLeft, .right = look_.width};
    if (row.opens && row.touch &&
        spots.Add(AreaOf(PartSpots::Part::kSwitch, spots.count, touched, places.top, places.bottom))) {
      left = touched.left;
      panel_.PlaceInk({.left = left, .top = places.top, .width = look_.thin, .height = places.lineTop - places.top},
                      PageLook::kRowLineInk);
    }
    room.right = std::max(left - look_.besideValue, room.left);
  }
  if (row.opens) {
    const Room mark = text_.Place(panel_, kOpensMark, look_.styles.plain, room, places.valueTop, Align::kRight);
    room.right = std::max(mark.left - (row.value.empty() ? look_.besideValue : look_.besideOpens), room.left);
  }
  if (!row.value.empty()) {
    // The value gets the right half of the space. If it is wider, it also gets
    // the part of the left half that the label does not need. ScreenText
    // shortens the value if it is still too wide.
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
      // The edges of a picture may be as white as the page.
      PlaceOutline(panel_, picture.picture, look_.thin, PageLook::kFrameInk);
    }
    room.left = std::min(picture.textLeft, room.right);
  }
  text_.PlaceShortened(panel_, row.label, labelStyle, room, places.labelTop);
  if (row.TextLines() > 1) {
    // StyleAt() makes the fonts image hold another face, so call it only for a
    // row that needs the italic. Put the italic on the baseline of the regular.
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
    // The outline also covers the lines above and below the row. Otherwise it
    // would look thicker beside them.
    const std::int32_t above = places.top - look_.thin;
    PlaceOutline(panel_, {.left = 0, .top = above, .width = look_.width, .height = places.bottom - above}, look_.thick);
  }
  spots.rows[spots.count++] = spot;
  return places.bottom;
}

void PageParts::PlaceSwitch(const SwitchPlaces& places, bool on) noexcept {
  if (on) {
    panel_.PlaceInk(places.track);
    panel_.Invert(places.knob);
  } else {
    PlaceOutline(panel_, places.track, look_.thin);
    panel_.PlaceInk(places.knob);
  }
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
    const std::int32_t after = text_.Place(panel_, which.data(), style, room, places.textTop).right;
    if (!foot.hold.empty() && text_.Width(foot.hold, style) <= room.right - after - look_.besideFootText) {
      text_.Place(panel_, foot.hold, style, room, places.textTop, Align::kRight);
    }
    return places.top;
  }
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
