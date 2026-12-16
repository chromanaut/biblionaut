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

// The words a touch screen's menu shows.
constexpr std::string_view kBackLabel = "Back";
constexpr std::string_view kEarlierLabel = "Previous";
constexpr std::string_view kLaterLabel = "Next";

// The widest room around the middle of a page `pageWidth` wide that is inside
// `room`, in which text is centered on the page.
Room Middle(Room room, std::int32_t pageWidth) noexcept {
  const std::int32_t middle = pageWidth / 2;
  const std::int32_t half = std::max<std::int32_t>(std::min(middle - room.left, room.right - middle), 0);
  return {.left = middle - half, .right = middle + half};
}

}  // namespace

MenuDrawer::MenuDrawer(layout::FaceSetting& setting, layout::FaceMeasure& measure) noexcept : text_(setting, measure) {}

MenuDrawer::Look MenuDrawer::Measure(GlyphPanel& panel, std::uint16_t margin) noexcept {
  Look look;
  look.plain = text_.ReadingStyle(Weight::kRegular);
  look.bold = text_.ReadingStyle(Weight::kBold);
  look.lineHeight = look.plain.lineHeight;
  look.pitch = look.lineHeight + (look.lineHeight / 2);
  look.box = std::max<std::int32_t>(look.lineHeight / 3, 2);
  look.edge = margin;
  look.width = panel.PageWidth();
  look.height = panel.PageHeight();
  look.line = {.left = look.edge, .right = look.width - look.edge};
  return look;
}

void MenuDrawer::PlaceRule(GlyphPanel& panel, const Look& look, std::int32_t top) noexcept {
  panel.PlaceInk({.left = look.line.left,
                  .top = top + look.lineHeight + (look.lineHeight / 4),
                  .width = look.line.right - look.line.left,
                  .height = std::clamp<std::int32_t>(look.lineHeight / 16, 1, 4)});
}

void MenuDrawer::PlaceMark(GlyphPanel& panel, const Look& look, std::int32_t top) noexcept {
  panel.PlaceInk(
      {.left = look.edge, .top = top + ((look.lineHeight - look.box) / 2), .width = look.box, .height = look.box});
}

MenuDrawer::Spots MenuDrawer::Draw(const Menu& menu, GlyphPanel& panel, std::uint16_t margin, bool touch) noexcept {
  panel.Clear();
  const Look look = Measure(panel, margin);
  const MenuSource& source = menu.Source();
  const std::uint16_t list = menu.List();
  Spots spots;
  spots.list = list;
  spots.depth = menu.Depth();
  spots.width = look.width;
  spots.pitch = look.pitch;
  // Half the space between the text of two rows.
  const std::int32_t halfGap = (look.pitch - look.lineHeight) / 2;
  // Where the list's text ends.
  const std::int32_t listBottom = look.height - look.edge;

  spots.back = PlaceTitleBar(panel, look, source.MenuTitle(list), touch);

  // As many of the list's items as there is room for: the window of items
  // that holds the mark. On a touch screen, a list longer than that gives
  // up the last row to the foot.
  const std::int32_t firstTop = look.edge + (2 * look.pitch);
  const auto fit = static_cast<std::size_t>(std::max<std::int32_t>((listBottom - firstTop) / look.pitch, 1));
  const std::size_t count = source.MenuCount(list);
  const bool foot = touch && count > fit && fit > 1;
  const std::size_t rows = foot ? fit - 1 : fit;
  const std::size_t first = menu.FirstShown(rows);
  for (std::size_t index = first; index < count && index < first + rows; ++index) {
    const std::int32_t top = firstTop + (static_cast<std::int32_t>(index - first) * look.pitch);
    if (index == menu.Mark()) {
      PlaceMark(panel, look, top);
    }
    const MenuItem item = source.MenuItemAt(list, index);
    const bool inForce = item.kind == MenuItem::Kind::kOption && item.current;
    const auto levels = static_cast<std::int32_t>(std::min(source.MenuIndent(list, index), kMostIndent));
    text_.PlaceShortened(
        panel, source.MenuLabel(list, index), inForce ? look.bold : look.plain,
        {.left = look.edge + look.lineHeight + (levels * (look.lineHeight / 2)), .right = look.line.right}, top);
  }
  spots.rowsTop = firstTop - halfGap;
  spots.first = first;
  spots.shown = first < count ? std::min<std::size_t>(rows, count - first) : 0;

  // The list's sample, below its items under a line, as far below the line
  // as the first item is below the title's: as many of its lines as the page
  // has room for. A list with a foot leaves no room for it.
  const std::string_view sample = source.MenuSample(list);
  if (!sample.empty() && !foot && spots.shown > 0) {
    const std::int32_t lastTop = firstTop + (static_cast<std::int32_t>(spots.shown - 1) * look.pitch);
    const std::int32_t sampleTop = lastTop + (2 * look.pitch);
    if (text_.PlaceLines(panel, sample, look.plain, look.line, sampleTop, listBottom) > 0) {
      PlaceRule(panel, look, lastTop);
    }
  }

  // The foot: Previous, which window is shown, and Next. Which window is
  // shown goes in the room between the two, a line height from each, and
  // is left out where it does not fit there.
  if (foot) {
    const std::int32_t footTop = listBottom - look.lineHeight;
    spots.footTop = footTop - halfGap;
    Room between = look.line;
    if (first > 0) {
      spots.earlier = true;
      spots.earlierFirst = first - rows;
      between.left = text_.Place(panel, kEarlierLabel, look.plain, look.line, footTop).right + look.lineHeight;
    }
    if (first + rows < count) {
      spots.later = true;
      spots.laterFirst = first + rows;
      between.right =
          text_.Place(panel, kLaterLabel, look.plain, look.line, footTop, Align::kRight).left - look.lineHeight;
    }
    std::array<char, 48> which{};
    std::snprintf(which.data(), which.size(), "%zu of %zu", (first / rows) + 1, (count + rows - 1) / rows);
    const std::string_view window(which.data());
    const Room middle = Middle(between, look.width);
    if (text_.Width(window, look.plain) <= middle.right - middle.left) {
      text_.Place(panel, window, look.plain, middle, footTop, Align::kCenter);
    }
  }
  return spots;
}

bool MenuDrawer::PlaceTitleBar(GlyphPanel& panel, const Look& look, std::string_view title, bool touch) noexcept {
  // The title, after Back at the right of the bar on a touch screen, and a
  // line under it.
  Room room = look.line;
  if (touch) {
    const Room back = text_.Place(panel, kBackLabel, look.bold, look.line, look.edge, Align::kRight);
    room.right = std::max<std::int32_t>(back.left - look.lineHeight, room.left);
  }
  text_.Place(panel, title, look.bold, room, look.edge);
  PlaceRule(panel, look, look.edge);
  return touch;
}

ControlSpots MenuDrawer::DrawControls(std::string_view title, std::span<const ControlRow> rows, std::size_t mark,
                                      GlyphPanel& panel, std::uint16_t margin, bool touch) noexcept {
  panel.Clear();
  const Look look = Measure(panel, margin);
  ControlSpots spots;
  spots.width = look.width;
  spots.back = PlaceTitleBar(panel, look, title, touch);
  // Half the space between the text of two rows of a list.
  const std::int32_t halfGap = (look.pitch - look.lineHeight) / 2;
  const std::int32_t firstTop = look.edge + (2 * look.pitch);
  spots.barBottom = firstTop - halfGap;
  // Each slider takes three rows of a list: its line of text, its track,
  // and the space after them.
  const std::int32_t rowPitch = 3 * look.pitch;
  // The track: a thin line, as thick as the mark up to the knob, which is twice
  // as wide as the mark and a line tall, centered on the value.
  const std::int32_t thin = std::max<std::int32_t>(look.box / 3, 1);
  const std::int32_t knobHalf = look.box;
  const std::int32_t from = look.edge + look.lineHeight;
  const std::int32_t to = std::max<std::int32_t>(look.line.right - knobHalf, from + 1);
  for (std::size_t index = 0; index < rows.size() && index < ControlSpots::kMostSliders; ++index) {
    const ControlRow& row = rows[index];
    const std::int32_t top = firstTop + (static_cast<std::int32_t>(index) * rowPitch);
    if (top + look.pitch + look.lineHeight > look.height - look.edge) {
      break;  // The row's track would not be on the page.
    }
    if (index == mark && rows.size() > 1) {
      PlaceMark(panel, look, top);
    }
    // The value at the right, and the label in the room before it.
    const Room value = text_.Place(panel, row.text, look.plain, look.line, top, Align::kRight);
    text_.Place(panel, row.label, look.plain,
                {.left = from, .right = std::max<std::int32_t>(value.left - look.lineHeight, from)}, top);

    const std::int32_t middle = top + look.pitch + (look.lineHeight / 2);
    const std::int32_t most = std::max<std::int32_t>(row.slider.most, 1);
    const std::int32_t at = std::clamp<std::int32_t>(row.slider.value, 0, most);
    const std::int32_t knob = from + static_cast<std::int32_t>((std::int64_t{to - from} * at) / most);
    panel.PlaceInk({.left = from, .top = middle - (thin / 2), .width = to - from, .height = thin});
    panel.PlaceInk({.left = from, .top = middle - (look.box / 2), .width = knob - from, .height = look.box});
    panel.PlaceInk({.left = knob - knobHalf,
                    .top = middle - (look.lineHeight / 2),
                    .width = 2 * knobHalf,
                    .height = look.lineHeight});
    spots.rows[index] = {.top = top - halfGap, .bottom = top - halfGap + rowPitch, .from = from, .to = to};
    spots.count = index + 1;
  }
  return spots;
}

MenuTap MenuDrawer::Spots::At(std::int32_t x, std::int32_t y) const noexcept {
  MenuTap tap;
  tap.list = list;
  tap.depth = depth;
  const bool right = x >= width / 2;
  if (y < rowsTop) {
    if (back && right) {
      tap.kind = MenuTap::Kind::kBack;
    }
    return tap;
  }
  if ((earlier || later) && y >= footTop) {
    if (!right && earlier) {
      tap.kind = MenuTap::Kind::kEarlier;
      tap.index = earlierFirst;
    } else if (right && later) {
      tap.kind = MenuTap::Kind::kLater;
      tap.index = laterFirst;
    }
    return tap;
  }
  const auto row = static_cast<std::size_t>((y - rowsTop) / pitch);
  if (row < shown) {
    tap.kind = MenuTap::Kind::kItem;
    tap.index = first + row;
  }
  return tap;
}

void MenuDrawer::DrawNote(std::string_view title, std::string_view text, GlyphPanel& panel,
                          std::uint16_t margin) noexcept {
  panel.Clear();
  const Look look = Measure(panel, margin);
  const std::int32_t bottom = look.height - look.edge;
  const std::int32_t titleLines = text_.PlaceLines(panel, title, look.bold, look.line, look.edge, bottom);
  // The text stands as far below the title's last line as a menu's first
  // item does below its title.
  const std::int32_t lastTop = look.edge + (std::max<std::int32_t>(titleLines - 1, 0) * look.lineHeight);
  if (titleLines > 0) {
    PlaceRule(panel, look, lastTop);
  }
  const std::int32_t top = titleLines > 0 ? lastTop + (2 * look.pitch) : look.edge;
  text_.PlaceLines(panel, text, look.plain, look.line, top, bottom);
}

std::int32_t MenuDrawer::DrawCaption(std::string_view text, GlyphPanel& panel, std::uint16_t margin) noexcept {
  panel.Clear();
  const Look look = Measure(panel, margin);
  const std::int32_t bottom = look.height - look.edge;
  const std::int32_t top = bottom - (text_.CountLines(text, look.plain, look.line) * look.lineHeight);
  text_.PlaceLines(panel, text, look.plain, look.line, top, bottom, Align::kCenter);
  return top;
}

void MenuDrawer::DrawBand(std::string_view text, GlyphPanel& panel, std::uint16_t margin) noexcept {
  const Look look = Measure(panel, margin);
  const std::int32_t bottom = look.height - look.edge;
  const std::int32_t top = bottom - (text_.CountLines(text, look.bold, look.line) * look.lineHeight);
  panel.LeaveOutFrom(top - (look.lineHeight / 2));
  text_.PlaceLines(panel, text, look.bold, look.line, top, bottom, Align::kCenter);
}

std::int32_t MenuDrawer::PageLineRoom() noexcept {
  const std::int32_t lineHeight = text_.SmallestStyle(Weight::kRegular).lineHeight;
  return lineHeight + (lineHeight / 3);
}

void MenuDrawer::DrawPageLines(const PageLines& lines, GlyphPanel& panel, std::uint16_t margin) noexcept {
  const ScreenText::Style style = text_.SmallestStyle(Weight::kRegular);
  const std::int32_t width = panel.PageWidth();
  const Room room{.left = margin, .right = width - margin};

  // The head: the text centered between the margins.
  if (!lines.head.empty()) {
    text_.PlaceShortened(panel, lines.head, style, Middle(room, width), margin, Align::kCenter);
  }

  // The foot: the page at the left, the battery at the right, and the
  // chapter's title centered in the room between them.
  const std::int32_t top = panel.PageHeight() - margin - style.lineHeight;
  Room between = room;
  if (!lines.page.empty()) {
    between.left = text_.Place(panel, lines.page, style, room, top).right + style.lineHeight;
  }
  if (!lines.battery.empty()) {
    between.right = text_.Place(panel, lines.battery, style, room, top, Align::kRight).left - style.lineHeight;
  }
  if (!lines.chapter.empty()) {
    text_.PlaceShortened(panel, lines.chapter, style, Middle(between, width), top, Align::kCenter);
  }
}

}  // namespace bn::reader
