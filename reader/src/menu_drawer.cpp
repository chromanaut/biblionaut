#include "reader/menu_drawer.h"

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

#include "reader/page_look.h"

namespace bn::reader {
namespace {

using Align = ScreenText::Align;
using Room = ScreenText::Room;

// What the buttons below a list do, besides the list's own verb.
constexpr std::string_view kBackLabel = "Back";
constexpr std::string_view kEarlierPage = "\xE2\x80\xB9 Page";
constexpr std::string_view kLaterPage = "Page \xE2\x80\xBA";

// Where a page's rows end: at the hints, or at the page's end.
std::int32_t RowsBottom(const PageLook& look, const MenuDrawer::Frame& frame) noexcept {
  return frame.hints ? HintPlaces(look).top : look.height;
}

// The room that a list's rows have on a page.
MenuRoom RoomOn(const PageLook& look, const MenuDrawer::Frame& frame) noexcept {
  const std::int32_t top = TitleBarPlaces(look).bottom;
  const std::int32_t bottom = RowsBottom(look, frame);
  const std::int32_t row = RowPlaces(look, {}, 0).Height();
  return {.whole = bottom - top,
          .footed = FootPlaces(look, bottom, frame.touch).top - top,
          .row = row,
          .second = RowPlaces(look, {.label = {}, .twoLines = true}, 0).Height() - row,
          .most = RowSpots::kMostRows};
}

// Lines of text at the foot of a page, above its margin: the room across the
// page that is clear of its lower corners, and the first line's top.
struct FootLines {
  Room room;
  std::int32_t top = 0;
  std::int32_t bottom = 0;
};
FootLines LinesAtFoot(const PageLook& look, const GlyphPanel& panel, ScreenText& screenText, std::string_view text,
                      const ScreenText::Style& style, std::uint16_t margin) noexcept {
  const std::int32_t bottom = look.height - margin;
  const Room room = look.across.InBand(panel, bottom - look.text, look.text);
  return {.room = room, .top = bottom - (screenText.CountLines(text, style, room) * look.text), .bottom = bottom};
}

}  // namespace

MenuDrawer::MenuDrawer(layout::FaceSetting& setting, layout::FaceMeasure& measure) noexcept : text_(setting, measure) {}

MenuDrawer::Spots MenuDrawer::Draw(const Menu& menu, GlyphPanel& panel, std::uint16_t margin,
                                   const Frame& frame) noexcept {
  panel.Clear();
  PageParts parts(panel, text_, margin);
  const PageLook& look = parts.Look();
  const MenuSource& source = menu.Source();
  const std::uint16_t list = menu.List();
  Spots spots;
  spots.list = list;
  spots.depth = menu.Depth();
  spots.parts.width = look.width;
  spots.parts.back = frame.touch && frame.back;
  std::int32_t top = parts.PlaceTitleBar(source.MenuTitle(list), spots.parts.back);
  spots.parts.barBottom = top;

  // The page of the list, in the room between the title bar and the hints.
  spots.room = RoomOn(look, frame);
  const Menu::Page page = menu.PageIn(spots.room);
  spots.first = page.first;
  spots.before = page.before;
  spots.after = page.after;
  if (frame.hints) {
    const bool turns = page.pages > 1;
    parts.PlaceHints({frame.back ? kBackLabel : std::string_view{}, source.MenuVerb(list),
                      turns ? kEarlierPage : std::string_view{}, turns ? kLaterPage : std::string_view{}});
  }
  if (page.pages > 1) {
    const PageFoot foot{.number = page.number, .pages = page.pages, .touch = frame.touch};
    spots.parts.footTop = parts.PlaceFoot(foot, RowsBottom(look, frame));
    spots.parts.earlier = foot.HasEarlier();
    spots.parts.later = foot.HasLater();
  }
  for (std::size_t index = page.first; index < page.first + page.count; ++index) {
    const MenuItem item = source.MenuItemAt(list, index);
    const MenuText text = source.MenuTextAt(list, index);
    const RowSpots::Row row =
        parts.PlaceRow({.label = text.label,
                        .second = item.second ? std::string_view(text.second) : std::string_view{},
                        .value = text.value,
                        .indent = text.indent,
                        .bold = item.kind == MenuItem::Kind::kOption && item.current,
                        .twoLines = item.second,
                        .secondItalic = text.secondItalic},
                       top, frame.mark && index == menu.Mark());
    spots.parts.rows[spots.parts.count++] = row;
    top = row.bottom;
  }
  return spots;
}

MenuRoom MenuDrawer::ListRoom(GlyphPanel& panel, std::uint16_t margin, const Frame& frame) noexcept {
  return RoomOn(PageLook(panel, text_, margin), frame);
}

RowSpots MenuDrawer::DrawRows(std::string_view title, std::span<const Row> rows, std::size_t mark, GlyphPanel& panel,
                              std::uint16_t margin, const Frame& frame, const Hints& hints,
                              const TextSample& sample) noexcept {
  panel.Clear();
  PageParts parts(panel, text_, margin);
  const PageLook& look = parts.Look();
  RowSpots spots;
  spots.width = look.width;
  spots.back = frame.touch;
  std::int32_t top = parts.PlaceTitleBar(title, frame.touch);
  spots.barBottom = top;
  const std::int32_t bottom = frame.hints ? parts.PlaceHints(hints) : look.height;
  for (std::size_t index = 0; index < rows.size() && index < RowSpots::kMostRows; ++index) {
    if (RowPlaces(look, rows[index], top).bottom > bottom) {
      break;
    }
    // Devices without a physical button row need the buttons even before
    // the first touch brings up Back.
    spots.rows[spots.count] = parts.PlaceRow(rows[index], top, frame.mark && index == mark, !frame.hints);
    top = spots.rows[spots.count++].bottom;
  }
  if (!sample.text.empty()) {
    const Room room = sample.margin ? Room{.left = *sample.margin, .right = look.width - *sample.margin} : look.across;
    text_.PlaceParagraph(panel, sample.text, sample.page, room, top + look.aboveSample, bottom - look.footSpace);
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
  PageParts parts(panel, text_, margin);
  const PageLook& look = parts.Look();
  const std::int32_t bottom = look.height - look.footSpace;
  const std::int32_t top = parts.PlaceTitleLines(title, bottom);
  text_.PlaceLines(panel, text, look.styles.plain, look.across, top + look.aboveNoteText, bottom);
}

std::int32_t MenuDrawer::DrawCaption(std::string_view text, GlyphPanel& panel, std::uint16_t margin) noexcept {
  panel.Clear();
  const PageLook look(panel, text_, margin);
  const FootLines lines = LinesAtFoot(look, panel, text_, text, look.styles.plain, margin);
  text_.PlaceLines(panel, text, look.styles.plain, lines.room, lines.top, lines.bottom, Align::kCenter);
  return lines.top;
}

void MenuDrawer::DrawBand(std::string_view text, GlyphPanel& panel, std::uint16_t margin) noexcept {
  const PageLook look(panel, text_, margin);
  const FootLines lines = LinesAtFoot(look, panel, text_, text, look.styles.bold, margin);
  // The band stays on the panel while the device sleeps, and the battery's
  // charge above the page would soon be wrong.
  panel.LeaveOutPassing();
  panel.LeaveOutFrom(lines.top - look.aboveBandText);
  text_.PlaceLines(panel, text, look.styles.bold, lines.room, lines.top, lines.bottom, Align::kCenter);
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
    text_.PlaceShortened(panel, lines.head, style, head.Middle(width), margin, Align::kCenter);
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
    text_.PlaceShortened(panel, lines.chapter, style, between.Middle(width), top, Align::kCenter);
  }
}

}  // namespace bn::reader
