#include "reader/menu_drawer.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <span>
#include <string_view>

namespace bn::reader {
namespace {

using Align = ScreenText::Align;
using Room = ScreenText::Room;
using Weight = ScreenText::Weight;

// The words of a page's title bar, its foot and its hints.
constexpr std::string_view kBackLabel = "Back";
constexpr std::string_view kEarlierLabel = "\xE2\x80\xB9 Previous";
constexpr std::string_view kLaterLabel = "Next \xE2\x80\xBA";
constexpr std::string_view kEarlierPage = "\xE2\x80\xB9 Page";
constexpr std::string_view kLaterPage = "Page \xE2\x80\xBA";

// The level of ink of a line between two rows, and between two hints.
constexpr std::uint8_t kLightInk = 1;
constexpr std::uint8_t kGrayInk = 2;

// The sizes of a page's text and of its title, in thousandths of the page's
// width: 22 and 26 pixels on an X4's page. The devices' panels are about as wide
// as each other, so the text is about the same size on each, whatever the
// density of its panel.
constexpr std::int32_t kTextSize = 46;
constexpr std::int32_t kTitleSize = 54;

// The widest room around the middle of a page `pageWidth` wide that is inside
// `room`, in which text is centered on the page.
Room Middle(Room room, std::int32_t pageWidth) noexcept {
  const std::int32_t middle = pageWidth / 2;
  const std::int32_t half = std::max<std::int32_t>(std::min(middle - room.left, room.right - middle), 0);
  return {.left = middle - half, .right = middle + half};
}

// Whether the row has a slider's track below its label.
bool HasTrack(const MenuDrawer::Row& row) noexcept {
  return row.control && row.control->kind == Control::Kind::kSlider;
}

// Whether the row has room for a second line under its label.
bool HasTwoLines(const MenuDrawer::Row& row) noexcept { return row.twoLines || !row.second.empty(); }

// Draw both signs as strokes, even when the font lacks a minus sign.
void PlaceStepButton(GlyphPanel& panel, const GlyphPanel::Area& box, std::int32_t stroke, bool plus) noexcept {
  const std::int32_t right = box.left + box.width;
  const std::int32_t bottom = box.top + box.height;
  panel.PlaceInk({.left = box.left, .top = box.top, .width = box.width, .height = stroke});
  panel.PlaceInk({.left = box.left, .top = bottom - stroke, .width = box.width, .height = stroke});
  panel.PlaceInk({.left = box.left, .top = box.top, .width = stroke, .height = box.height});
  panel.PlaceInk({.left = right - stroke, .top = box.top, .width = stroke, .height = box.height});
  const std::int32_t x = box.left + box.width / 2;
  const std::int32_t y = box.top + box.height / 2;
  const std::int32_t arm = box.height / 4;
  panel.PlaceInk({.left = x - arm, .top = y - stroke, .width = 2 * arm, .height = 2 * stroke});
  if (plus) {
    panel.PlaceInk({.left = x - stroke, .top = y - arm, .width = 2 * stroke, .height = 2 * arm});
  }
}

}  // namespace

MenuDrawer::MenuDrawer(layout::FaceSetting& setting, layout::FaceMeasure& measure) noexcept : text_(setting, measure) {}

MenuDrawer::Look MenuDrawer::Measure(GlyphPanel& panel, std::uint16_t margin) noexcept {
  Look look;
  look.width = panel.PageWidth();
  look.height = panel.PageHeight();
  const auto size = [&look](std::int32_t thousandths) {
    return static_cast<std::uint16_t>(((look.width * thousandths) + 500) / 1000);
  };
  look.title = text_.StyleAt(size(kTitleSize), Weight::kBold);
  look.textSize = size(kTextSize);
  look.plain = text_.StyleAt(look.textSize, Weight::kRegular);
  look.bold = text_.StyleAt(look.textSize, Weight::kBold);
  const std::int32_t line = look.plain.lineHeight;
  const std::int32_t inset = std::max<std::int32_t>(margin, (line * 2) / 3);
  look.line = {.left = inset, .right = look.width - inset};
  look.pad = (line * 2) / 5;
  look.thin = std::clamp<std::int32_t>(line / 15, 1, 4);
  look.thick = std::clamp<std::int32_t>(line / 10, 2, 6);
  return look;
}

std::int32_t MenuDrawer::PlaceTitleBar(GlyphPanel& panel, const Look& look, std::string_view title,
                                       bool back) noexcept {
  const std::int32_t top = look.title.lineHeight / 2;
  Room room = look.line.InBand(panel, top, look.title.lineHeight);
  if (back) {
    // Level with the title's baseline, with a line under it.
    const std::int32_t backTop = top + look.title.baseline - look.plain.baseline;
    const Room backRoom = look.line.InBand(panel, backTop, look.plain.lineHeight);
    const Room word = text_.Place(panel, kBackLabel, look.plain, backRoom, backTop, Align::kRight);
    panel.PlaceInk({.left = word.left,
                    .top = backTop + look.plain.baseline + (2 * look.thin),
                    .width = word.right - word.left,
                    .height = look.thin});
    room.right = std::max<std::int32_t>(word.left - look.plain.lineHeight, room.left);
  }
  text_.PlaceShortened(panel, title, look.title, room, top);
  const std::int32_t bottom = TitleBarHeight(look);
  panel.PlaceInk({.left = 0, .top = bottom - look.thick, .width = look.width, .height = look.thick});
  return bottom;
}

std::int32_t MenuDrawer::TitleBarHeight(const Look& look) noexcept {
  const std::int32_t top = look.title.lineHeight / 2;
  return top + look.title.lineHeight + ((look.title.lineHeight * 2) / 5) + look.thick;
}

std::int32_t MenuDrawer::PlaceRow(GlyphPanel& panel, const Look& look, const Row& row, std::int32_t top, bool marked,
                                  RowSpots& spots, bool sliderButtons) noexcept {
  const std::int32_t line = look.plain.lineHeight;
  const std::int32_t texts = HasTwoLines(row) ? 2 * line : line;
  const std::int32_t bottom = top + RowHeight(look, row);
  // The value at the right, in the middle of the row's lines, and the label in
  // the room before it.
  const Room rowRoom = look.line.InBand(panel, top + look.pad, bottom - top - 2 * look.pad - look.thin);
  Room room = rowRoom;
  if (!row.value.empty()) {
    const Room value =
        text_.Place(panel, row.value, look.plain, rowRoom, top + look.pad + ((texts - line) / 2), Align::kRight);
    room.right = std::max<std::int32_t>(value.left - (line / 2), room.left);
  }
  room.left += static_cast<std::int32_t>(std::min(row.indent, kMostIndent)) * (line / 2);
  const std::int32_t labelTop = top + look.pad + (row.second.empty() ? (texts - line) / 2 : 0);
  text_.PlaceShortened(panel, row.label, row.bold ? look.bold : look.plain, room, labelTop);
  if (!row.second.empty()) {
    // Only a row that needs the italic asks for it, so that a menu without one
    // holds no face for it. Its baseline is where the regular's would be.
    const ScreenText::Style style =
        row.secondItalic ? text_.StyleAt(look.textSize, Weight::kRegular, ScreenText::Slant::kItalic) : look.plain;
    text_.PlaceShortened(panel, row.second, style, room, top + look.pad + line + look.plain.baseline - style.baseline);
  }
  RowSpots::Row& spot = spots.rows[spots.count++];
  if (row.control && row.control->kind == Control::Kind::kSlider) {
    // The track: a thin line, thicker up to the knob, which stands on the value.
    const std::int32_t knobHeight = (line * 2) / 3;
    const std::int32_t knobHalf = line / 4;
    const std::int32_t trackTop = top + look.pad + texts + (line / 3);
    const std::int32_t middle = trackTop + (knobHeight / 2);
    Room track = rowRoom;
    const std::int32_t width = (4 * line) / 3;
    const std::int32_t gap = line / 2;
    if (sliderButtons && track.right - track.left >= 2 * (width + gap) + line) {
      const std::int32_t buttonTop = middle - (line / 2);
      PlaceStepButton(panel, {.left = track.left, .top = buttonTop, .width = width, .height = line}, look.thin, false);
      PlaceStepButton(panel, {.left = track.right - width, .top = buttonTop, .width = width, .height = line}, look.thin,
                      true);
      track.left += width + gap;
      track.right -= width + gap;
      // Split each gap between the adjacent button and the track.
      spot.buttonGap = static_cast<std::int16_t>(knobHalf + gap / 2);
    }
    const std::int32_t from = track.left + knobHalf;
    const std::int32_t to = std::max<std::int32_t>(track.right - knobHalf, from + 1);
    const std::int32_t most = std::max<std::int32_t>(row.control->most, 1);
    const std::int32_t at = std::clamp<std::int32_t>(row.control->value, 0, most);
    const std::int32_t knob = from + static_cast<std::int32_t>((std::int64_t{to - from} * at) / most);
    const std::int32_t filled = look.thin * 3;
    panel.PlaceInk(
        {.left = track.left, .top = middle - (look.thin / 2), .width = track.right - track.left, .height = look.thin});
    panel.PlaceInk({.left = track.left, .top = middle - (filled / 2), .width = knob - track.left, .height = filled});
    panel.PlaceInk({.left = knob - knobHalf, .top = trackTop, .width = 2 * knobHalf, .height = knobHeight});
    spot.from = static_cast<std::int16_t>(from);
    spot.to = static_cast<std::int16_t>(to);
  }
  panel.PlaceInk({.left = 0, .top = bottom - look.thin, .width = look.width, .height = look.thin}, kLightInk);
  if (marked) {
    // The outline covers the line above the row, as it does the one below it,
    // so that neither makes it look thicker there.
    const std::int32_t above = top - look.thin;
    const std::int32_t height = bottom - above;
    panel.PlaceInk({.left = 0, .top = above, .width = look.width, .height = look.thick});
    panel.PlaceInk({.left = 0, .top = bottom - look.thick, .width = look.width, .height = look.thick});
    panel.PlaceInk({.left = 0, .top = above, .width = look.thick, .height = height});
    panel.PlaceInk({.left = look.width - look.thick, .top = above, .width = look.thick, .height = height});
  }
  spot.top = static_cast<std::int16_t>(top);
  spot.bottom = static_cast<std::int16_t>(bottom);
  return bottom;
}

std::int32_t MenuDrawer::RowHeight(const Look& look, const Row& row) noexcept {
  const std::int32_t line = look.plain.lineHeight;
  return (HasTwoLines(row) ? 2 * line : line) + (HasTrack(row) ? (line / 3) + ((line * 2) / 3) : 0) + (2 * look.pad) +
         look.thin;
}

std::int32_t MenuDrawer::FootHeight(const Look& look, bool touch) noexcept {
  // Higher for a finger, which taps it.
  const std::int32_t line = look.plain.lineHeight;
  return look.thin + line + (2 * (touch ? (line * 2) / 3 : line / 5));
}

std::int32_t MenuDrawer::HintsHeight(const Look& look) noexcept {
  return look.thick + look.plain.lineHeight + (2 * (look.plain.lineHeight / 5));
}

std::int32_t MenuDrawer::PlaceFoot(GlyphPanel& panel, const Look& look, const Menu::Page& page, std::int32_t bottom,
                                   bool touch, RowSpots& spots) noexcept {
  const std::int32_t height = FootHeight(look, touch);
  const std::int32_t top = bottom - height;
  panel.PlaceInk({.left = 0, .top = top, .width = look.width, .height = look.thin});
  const ScreenText::Style& style = look.plain;
  const std::int32_t textTop = top + look.thin + ((height - look.thin - style.lineHeight) / 2);
  const Room room = look.line.InBand(panel, textTop, style.lineHeight);
  std::array<char, 56> which{};
  if (!touch) {
    std::snprintf(which.data(), which.size(), "Page %zu of %zu", page.number + 1, page.pages);
    text_.Place(panel, which.data(), style, room, textTop);
    return top;
  }
  spots.footTop = top;
  Room between = room;
  if (page.number > 0) {
    spots.earlier = true;
    between.left = text_.Place(panel, kEarlierLabel, style, room, textTop).right + style.lineHeight;
  }
  if (page.number + 1 < page.pages) {
    spots.later = true;
    between.right = text_.Place(panel, kLaterLabel, style, room, textTop, Align::kRight).left - style.lineHeight;
  }
  std::snprintf(which.data(), which.size(), "%zu of %zu", page.number + 1, page.pages);
  const Room middle = Middle(between, look.width);
  if (text_.Width(which.data(), style) <= middle.right - middle.left) {
    text_.Place(panel, which.data(), style, middle, textTop, Align::kCenter);
  }
  return top;
}

std::int32_t MenuDrawer::PlaceHints(GlyphPanel& panel, const Look& look, const Hints& hints) noexcept {
  const std::int32_t top = look.height - HintsHeight(look);
  const std::int32_t textTop = top + look.thick + (look.plain.lineHeight / 5);
  const Room safe = Room{.left = 0, .right = look.width}.InBand(panel, textTop, look.plain.lineHeight);
  panel.PlaceInk({.left = 0, .top = top, .width = look.width, .height = look.thick});
  for (std::size_t button = 0; button < hints.size(); ++button) {
    const auto column = [&look, &hints](std::size_t which) {
      return static_cast<std::int32_t>((static_cast<std::size_t>(look.width) * which) / hints.size());
    };
    const Room room{.left = column(button), .right = column(button + 1)};
    if (button > 0) {
      panel.PlaceInk({.left = room.left, .top = top, .width = look.thin, .height = look.height - top}, kGrayInk);
    }
    const Room label{.left = std::max(room.left, safe.left), .right = std::min(room.right, safe.right)};
    text_.PlaceShortened(panel, hints[button], look.plain, label, textTop, Align::kCenter);
  }
  return top;
}

MenuDrawer::Spots MenuDrawer::Draw(const Menu& menu, GlyphPanel& panel, std::uint16_t margin,
                                   const Frame& frame) noexcept {
  panel.Clear();
  const Look look = Measure(panel, margin);
  const MenuSource& source = menu.Source();
  const std::uint16_t list = menu.List();
  Spots spots;
  spots.list = list;
  spots.depth = menu.Depth();
  spots.parts.width = look.width;
  spots.parts.back = frame.touch && frame.back;
  std::int32_t top = PlaceTitleBar(panel, look, source.MenuTitle(list), spots.parts.back);
  spots.parts.barBottom = top;

  // The page of the list, in the room between the title bar and the hints.
  const std::int32_t hintsTop = look.height - (frame.hints ? HintsHeight(look) : 0);
  spots.room = RoomIn(look, frame);
  const Menu::Page page = menu.PageIn(spots.room);
  spots.first = page.first;
  spots.before = page.before;
  spots.after = page.after;
  if (frame.hints) {
    const bool turns = page.pages > 1;
    PlaceHints(panel, look,
               {frame.back ? kBackLabel : std::string_view{}, source.MenuVerb(list),
                turns ? kEarlierPage : std::string_view{}, turns ? kLaterPage : std::string_view{}});
  }
  if (page.pages > 1) {
    PlaceFoot(panel, look, page, hintsTop, frame.touch, spots.parts);
  }
  for (std::size_t index = page.first; index < page.first + page.count; ++index) {
    const MenuItem item = source.MenuItemAt(list, index);
    const MenuText text = source.MenuTextAt(list, index);
    top = PlaceRow(panel, look,
                   {.label = text.label,
                    .second = item.second ? std::string_view(text.second) : std::string_view{},
                    .value = text.value,
                    .indent = text.indent,
                    .bold = item.kind == MenuItem::Kind::kOption && item.current,
                    .twoLines = item.second,
                    .secondItalic = text.secondItalic},
                   top, frame.mark && index == menu.Mark(), spots.parts);
  }
  return spots;
}

MenuRoom MenuDrawer::ListRoom(GlyphPanel& panel, std::uint16_t margin, const Frame& frame) noexcept {
  return RoomIn(Measure(panel, margin), frame);
}

MenuRoom MenuDrawer::RoomIn(const Look& look, const Frame& frame) noexcept {
  const std::int32_t top = TitleBarHeight(look);
  const std::int32_t hintsTop = look.height - (frame.hints ? HintsHeight(look) : 0);
  return {.whole = hintsTop - top,
          .footed = hintsTop - top - FootHeight(look, frame.touch),
          .row = RowHeight(look, {}),
          .second = look.plain.lineHeight,
          .most = RowSpots::kMostRows};
}

RowSpots MenuDrawer::DrawRows(std::string_view title, std::span<const Row> rows, std::size_t mark, GlyphPanel& panel,
                              std::uint16_t margin, const Frame& frame, const Hints& hints,
                              const TextSample& sample) noexcept {
  panel.Clear();
  const Look look = Measure(panel, margin);
  RowSpots spots;
  spots.width = look.width;
  spots.back = frame.touch;
  std::int32_t top = PlaceTitleBar(panel, look, title, frame.touch);
  spots.barBottom = top;
  const std::int32_t bottom = frame.hints ? PlaceHints(panel, look, hints) : look.height;
  for (std::size_t index = 0; index < rows.size() && index < RowSpots::kMostRows; ++index) {
    if (top + RowHeight(look, rows[index]) > bottom) {
      break;
    }
    // Devices without a physical button row need the buttons even before
    // the first touch brings up Back.
    top = PlaceRow(panel, look, rows[index], top, frame.mark && index == mark, spots, !frame.hints);
  }
  if (!sample.text.empty()) {
    const Room preview = sample.margin ? Room{.left = *sample.margin, .right = look.width - *sample.margin} : look.line;
    text_.PlaceParagraph(panel, sample.text, sample.page, preview, top + look.plain.lineHeight, bottom - look.pad);
  }
  return spots;
}

MenuTap MenuDrawer::Spots::At(std::int32_t x, std::int32_t y) const noexcept {
  MenuTap tap;
  tap.list = list;
  tap.depth = depth;
  const RowSpots::Hit hit = parts.At(x, y);
  switch (hit.part) {
    case RowSpots::Part::kNothing:
      break;
    case RowSpots::Part::kBack:
      tap.kind = MenuTap::Kind::kBack;
      break;
    case RowSpots::Part::kRow:
      tap.kind = MenuTap::Kind::kItem;
      tap.index = first + hit.row;
      break;
    case RowSpots::Part::kEarlier:
      return ForSwipe(Swipe::kDown);
    case RowSpots::Part::kLater:
      return ForSwipe(Swipe::kUp);
  }
  return tap;
}

MenuTap MenuDrawer::Spots::ForSwipe(Swipe swipe) const noexcept {
  MenuTap tap{.list = list, .depth = depth};
  // Touch navigation stops at the ends, even though physical keys wrap.
  if (swipe == Swipe::kRight && parts.back) {
    tap.kind = MenuTap::Kind::kBack;
  } else if (swipe == Swipe::kUp && after != 0) {
    tap.kind = MenuTap::Kind::kLater;
    tap.index = after;
  } else if (swipe == Swipe::kDown && first != 0) {
    tap.kind = MenuTap::Kind::kEarlier;
    tap.index = before;
  }
  return tap;
}

void MenuDrawer::DrawNote(std::string_view title, std::string_view text, GlyphPanel& panel,
                          std::uint16_t margin) noexcept {
  panel.Clear();
  const Look look = Measure(panel, margin);
  const std::int32_t bottom = look.height - look.pad;
  std::int32_t top = look.title.lineHeight / 2;
  top += text_.PlaceLines(panel, title, look.title, look.line, top, bottom) * look.title.lineHeight;
  top += (look.title.lineHeight * 2) / 5;
  panel.PlaceInk({.left = 0, .top = top, .width = look.width, .height = look.thick});
  text_.PlaceLines(panel, text, look.plain, look.line, top + look.thick + look.plain.lineHeight, bottom);
}

std::int32_t MenuDrawer::DrawCaption(std::string_view text, GlyphPanel& panel, std::uint16_t margin) noexcept {
  panel.Clear();
  const Look look = Measure(panel, margin);
  const std::int32_t bottom = look.height - margin;
  const Room room = look.line.InBand(panel, bottom - look.plain.lineHeight, look.plain.lineHeight);
  const std::int32_t top = bottom - (text_.CountLines(text, look.plain, room) * look.plain.lineHeight);
  text_.PlaceLines(panel, text, look.plain, room, top, bottom, Align::kCenter);
  return top;
}

void MenuDrawer::DrawBand(std::string_view text, GlyphPanel& panel, std::uint16_t margin) noexcept {
  const Look look = Measure(panel, margin);
  const std::int32_t bottom = look.height - margin;
  const Room room = look.line.InBand(panel, bottom - look.plain.lineHeight, look.plain.lineHeight);
  const std::int32_t top = bottom - (text_.CountLines(text, look.bold, room) * look.plain.lineHeight);
  // The band stays on the panel while the device sleeps, and the battery's
  // charge above the page would soon be wrong.
  panel.LeaveOutPassing();
  panel.LeaveOutFrom(top - (look.plain.lineHeight / 2));
  text_.PlaceLines(panel, text, look.bold, room, top, bottom, Align::kCenter);
}

std::int32_t MenuDrawer::PageLineRoom() noexcept {
  const std::int32_t lineHeight = text_.SmallestReadingStyle().lineHeight;
  return lineHeight + (lineHeight / 3);
}

void MenuDrawer::DrawPageLines(const PageLines& lines, GlyphPanel& panel, std::uint16_t margin) noexcept {
  const ScreenText::Style style = text_.SmallestReadingStyle();
  const std::int32_t width = panel.PageWidth();
  const Room page{.left = margin, .right = width - margin};

  Room head = page.InBand(panel, margin, style.lineHeight);
  if (!lines.battery.empty()) {
    const std::size_t first = panel.Glyphs().size();
    head.right = text_.Place(panel, lines.battery, style, head, margin, Align::kRight).left - style.lineHeight;
    panel.MarkPassing(first);
  }
  if (!lines.head.empty()) {
    text_.PlaceShortened(panel, lines.head, style, Middle(head, width), margin, Align::kCenter);
  }

  const std::int32_t top = panel.PageHeight() - margin - style.lineHeight;
  const Room room = page.InBand(panel, top, style.lineHeight);
  Room between = room;
  if (!lines.page.empty()) {
    between.left = text_.Place(panel, lines.page, style, room, top).right + style.lineHeight;
  }
  if (!lines.progress.empty() && text_.Width(lines.progress, style) <= between.right - between.left) {
    between.right = text_.Place(panel, lines.progress, style, between, top, Align::kRight).left - style.lineHeight;
  }
  if (!lines.chapter.empty()) {
    text_.PlaceShortened(panel, lines.chapter, style, Middle(between, width), top, Align::kCenter);
  }
}

}  // namespace bn::reader
