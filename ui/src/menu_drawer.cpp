#include "ui/menu_drawer.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <utility>

#include "ui/page_look.h"
#include "ui/prose_lines.h"
#include "ui/shapes.h"

namespace bn::ui {
namespace {

using Align = ScreenText::Align;
using Room = ScreenText::Room;

// The label of Back in a title bar, and the hints that do not come from the
// screen.
constexpr std::string_view kBackLabel = "\xE2\x80\xB9 Back";
constexpr std::string_view kEarlierPage = "\xE2\x80\xB9 Page";
constexpr std::string_view kLaterPage = "Page \xE2\x80\xBA";
constexpr std::string_view kEarlierTab = "\xE2\x80\xB9 Tab";
constexpr std::string_view kLaterTab = "Tab \xE2\x80\xBA";

// A wrapped title ends above the middle of the page, so that the rows have
// room. This is the divisor of the page's height.
constexpr std::int32_t kWrappedTitleShare = 2;

bool HasTabs(const MenuDrawer::Frame& frame) noexcept { return !frame.tabs.names.empty(); }

// Returns the top of a page's first row, below the tabs and a title of one
// line.
std::int32_t RowsTop(const PageLook& look, const MenuDrawer::Frame& frame) noexcept {
  const std::int32_t top = HasTabs(frame) ? TabPlaces(look).bottom : 0;
  return frame.title ? TitlePlaces::OfBar(look, top).bottom : top;
}

// Places the tabs and the title bar. If `back` is set, Back is at the left of
// the title. Returns where they end, which is RowsTop() unless the title
// wraps.
std::int32_t PlaceTop(PageParts& parts, const MenuDrawer::Frame& frame, PageTitle title, bool back,
                      PartSpots& spots) noexcept {
  const std::int32_t top = HasTabs(frame) ? parts.PlaceTabs(frame.tabs, spots) : 0;
  if (!frame.title) {
    return top;
  }
  if (title.wraps) {
    return parts.PlaceTitleLines(title.text, top, parts.Look().height / kWrappedTitleShare);
  }
  if (back) {
    title.before = {.text = kBackLabel, .part = PartSpots::Part::kBack};
  }
  return parts.PlaceTitleBar(title, top, spots);
}

// Returns where a page's rows end: at the hints, or at the bottom of the page.
std::int32_t RowsBottom(const PageLook& look, const MenuDrawer::Frame& frame) noexcept {
  return frame.hints ? HintPlaces(look).top : look.height;
}

// Returns the row of an item, without its text.
PageRow RowOf(const MenuItem& item) noexcept {
  return {.label = {},
          .bold = item.kind == MenuItem::Kind::kOption && item.current,
          .lines = 1 + (item.second ? 1 : 0) + (item.third ? 1 : 0),
          .bar = item.bar};
}

// Returns the room for a list's rows if the first row begins at `top`.
// `inverted` is whether the headings are white on black.
MenuRoom RoomOn(const PageLook& look, const MenuDrawer::Frame& frame, std::int32_t top, bool inverted) noexcept {
  const std::int32_t bottom = RowsBottom(look, frame);
  const std::int32_t row = RowPlaces(look, {}, 0).Height();
  return {.whole = bottom - top,
          .footed = FootPlaces(look, bottom, frame.ForFinger()).top - top,
          .row = row,
          .second = RowPlaces(look, {.label = {}, .lines = 2}, 0).Height() - row,
          .bar = RowPlaces(look, {.label = {}, .bar = true}, 0).Height() - row,
          .least = frame.ForFinger() ? look.touchRow : 0,
          .heading = TitlePlaces::OfHeading(look, 0, inverted).Height(),
          .most = PartSpots::kMostRows,
          .line = look.text,
          .proseSpace = 2 * look.rowPad};
}

// Returns how far below the title bar the `count` lines of a list of prose can
// reach. This is the top of the foot, or the end of the room for rows if all
// lines fit on one page only without a foot. It must agree with Menu::PageIn().
std::int32_t ProseReach(const MenuRoom& room, std::size_t count) noexcept {
  const std::uint64_t height =
      (std::uint64_t{count} * static_cast<std::uint32_t>(room.line)) + static_cast<std::uint32_t>(room.proseSpace);
  const bool onePage = std::cmp_less_equal(height, room.whole);
  return onePage && std::cmp_greater(height, room.footed) ? room.whole : room.footed;
}

// Returns the room across the page for lines of prose that reach `reach` pixels
// below the title bar. It is clear of the corners over that whole height, so
// that every line has the same width.
Room ProseRoom(const PageLook& look, const GlyphPanel& panel, const MenuDrawer::Frame& frame,
               std::int32_t reach) noexcept {
  return look.across.InBand(panel, RowsTop(look, frame), reach);
}

// The place for lines of text at the foot of a page, clear of the lower
// corners.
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
  spots.back = frame.ForFinger() && frame.back;
  const std::string title = source.MenuTitle(list);
  const std::string detail = source.MenuDetail(list);
  const PartSpots::Part detailPart =
      frame.ForFinger() && source.MenuDetailActs(list) ? PartSpots::Part::kTitleDetail : PartSpots::Part::kNothing;
  std::int32_t top =
      PlaceTop(parts, frame,
               {.text = title, .detail = {.text = detail, .part = detailPart}, .wraps = source.MenuWrapsTitle(list)},
               spots.back, spots.parts);

  const bool inverted = source.MenuInvertsHeadings(list);
  spots.room = RoomOn(look, frame, top, inverted);
  const Menu::Page page = menu.PageIn(spots.room);
  spots.first = page.first;
  spots.before = page.before;
  spots.after = page.after;
  const bool tabsMarked = HasTabs(frame) && frame.tabs.marked;
  if (frame.hints) {
    ButtonHints hints = {frame.back ? source.MenuLeave(list) : std::string_view{}};
    if (!tabsMarked) {
      hints[1] = source.MenuVerb(list);
    }
    if (HasTabs(frame) && (tabsMarked || page.pages < 2)) {
      hints[2] = kEarlierTab;
      hints[3] = kLaterTab;
    } else if (page.pages > 1) {
      hints[2] = kEarlierPage;
      hints[3] = kLaterPage;
    }
    parts.PlaceHints(hints);
  }
  if (page.pages > 1) {
    // The foot is directly above the two buttons that skip pages. While the mark
    // is on the tabs, those buttons change the tab instead.
    std::array<char, 40> hold{};
    if (page.Skips() && frame.hints && !tabsMarked) {
      std::snprintf(hold.data(), hold.size(), "Hold to skip %zu pages", Menu::kSkipPages);
    }
    parts.PlaceFoot({.number = page.number, .pages = page.pages, .touch = frame.ForFinger(), .hold = hold.data()},
                    RowsBottom(look, frame), spots.parts);
  }
  // Places the heading of item `index` above the next row.
  const auto placeHeading = [&](std::size_t index) {
    const MenuHeading heading = source.MenuHeadingAt(list, index);
    const PartSpots::Part part =
        frame.ForFinger() && heading.acts ? PartSpots::Part::kDetail : PartSpots::Part::kNothing;
    top = parts.PlaceHeading(
        {.text = heading.text, .detail = {.text = heading.detail, .part = part, .which = spots.parts.count}}, inverted,
        top, spots.parts);
  };
  if (source.MenuProse(list)) {
    const Room room = ProseRoom(look, panel, frame, ProseReach(spots.room, source.MenuCount(list)));
    top += look.rowPad;
    for (std::size_t index = page.first; index < page.first + page.count; ++index, top += look.text) {
      static_cast<void>(text_.Place(panel, source.MenuTextAt(list, index).label, look.styles.plain, room, top));
    }
    return spots;
  }
  if (page.heading) {
    placeHeading(*page.heading);
  }
  for (std::size_t index = page.first; index < page.first + page.count; ++index) {
    const MenuItem item = source.MenuItemAt(list, index);
    if (item.heading) {
      placeHeading(index);
    }
    const MenuText text = source.MenuTextAt(list, index);
    PageRow row = RowOf(item);
    row.label = text.label;
    row.second = item.second ? std::string_view(text.second) : std::string_view{};
    row.third = item.third ? std::string_view(text.third) : std::string_view{};
    row.value = text.value;
    row.opens = text.opens;
    row.switchOn = text.switchOn;
    row.indent = text.indent;
    row.bold = row.bold || text.labelBold;
    row.secondItalic = text.secondItalic;
    row.percent = text.percent;
    row.picture = text.picture;
    row.touch = frame.ForFinger() && !item.figure;
    row.tall = item.tall;
    top = parts.PlaceRow(row, top, frame.mark && !tabsMarked && index == menu.Mark(), false, spots.parts);
  }
  return spots;
}

void MenuDrawer::BreakProse(std::size_t paragraphs, const std::function<std::string_view(std::size_t)>& paragraphAt,
                            GlyphPanel& panel, std::uint16_t margin, const Frame& frame, ProseLines& lines) noexcept {
  const PageLook look(panel, text_, margin);
  const MenuRoom rows = RoomOn(look, frame, RowsTop(look, frame), false);
  const auto widthFor = [&](std::int32_t reach) {
    const Room room = ProseRoom(look, panel, frame, reach);
    return room.right - room.left;
  };
  const auto breakAt = [&](std::int32_t width) {
    lines.Clear();
    for (std::size_t index = 0; index < paragraphs && !lines.Cut(); ++index) {
      lines.Add(paragraphAt(index), text_, look.styles.plain, width);
    }
  };
  // First, break the text for pages with a foot. Their lines end above the
  // lower corners, so these lines have the most room.
  breakAt(widthFor(rows.footed));
  // If all lines fit on one page only without a foot, they can reach the lower
  // corners, where the room may be narrower.
  if (ProseReach(rows, lines.Count()) != rows.footed && widthFor(rows.whole) != widthFor(rows.footed)) {
    breakAt(widthFor(rows.whole));
  }
}

MenuRoom MenuDrawer::ListRoom(GlyphPanel& panel, std::uint16_t margin, const Frame& frame,
                              bool invertedHeadings) noexcept {
  const PageLook look(panel, text_, margin);
  return RoomOn(look, frame, RowsTop(look, frame), invertedHeadings);
}

RowPictureSize MenuDrawer::PictureRoom(const MenuItem& item, GlyphPanel& panel, std::uint16_t margin) noexcept {
  return PicturePlaces::RoomIn(PageLook(panel, text_, margin), RowOf(item));
}

PartSpots MenuDrawer::DrawRows(std::string_view title, std::span<const Row> rows, std::size_t mark, GlyphPanel& panel,
                               std::uint16_t margin, const Frame& frame, const Hints& hints,
                               const TextSample& sample) noexcept {
  panel.Clear();
  PageParts parts(panel, text_, margin);
  const PageLook& look = parts.Look();
  PartSpots spots;
  std::int32_t top = PlaceTop(parts, frame, {.text = title}, frame.ForFinger(), spots);
  const std::int32_t bottom = frame.hints ? parts.PlaceHints(hints) : look.height;
  for (std::size_t index = 0; index < rows.size() && index < PartSpots::kMostRows; ++index) {
    PageRow row = rows[index];
    row.touch = frame.ForFinger();
    if (RowPlaces(look, row, top).bottom > bottom) {
      break;
    }
    top = parts.PlaceRow(row, top, frame.mark && index == mark, frame.ForFinger(), spots);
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
  const PartSpots::Hit hit = parts.At(x, y);
  switch (hit.part) {
    case PartSpots::Part::kNothing:
      break;
    case PartSpots::Part::kBack:
      tap.kind = MenuTap::Kind::kBack;
      break;
    case PartSpots::Part::kTitleDetail:
      tap.kind = MenuTap::Kind::kTitleDetail;
      break;
    case PartSpots::Part::kRow:
      tap.kind = MenuTap::Kind::kItem;
      tap.index = first + hit.which;
      break;
    case PartSpots::Part::kEarlier:
      return ForSwipe(Swipe::kDown);
    case PartSpots::Part::kLater:
      return ForSwipe(Swipe::kUp);
    case PartSpots::Part::kTab:
      tap.kind = MenuTap::Kind::kTab;
      tap.index = hit.which;
      break;
    case PartSpots::Part::kDetail:
      tap.kind = MenuTap::Kind::kDetail;
      tap.index = first + hit.which;
      break;
    case PartSpots::Part::kSwitch:
      tap.kind = MenuTap::Kind::kSwitch;
      tap.index = first + hit.which;
      break;
  }
  return tap;
}

MenuTap MenuDrawer::Spots::ForSwipe(Swipe swipe) const noexcept {
  MenuTap tap{.list = list, .depth = depth};
  // Swipes, Previous, and Next stop at the ends of the list. The buttons wrap
  // around.
  if (swipe == Swipe::kRight && back) {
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

PartSpots MenuDrawer::DrawNote(const Note& note, GlyphPanel& panel, std::uint16_t margin, const Frame& frame) noexcept {
  panel.Clear();
  PageParts parts(panel, text_, margin);
  const PageLook& look = parts.Look();
  PartSpots spots;
  const bool tabs = HasTabs(frame);
  std::int32_t top = tabs ? parts.PlaceTabs(frame.tabs, spots) : 0;
  std::int32_t bottom = look.height;
  if (frame.hints) {
    ButtonHints hints = {std::string_view{}, note.action};
    if (tabs) {
      hints[2] = kEarlierTab;
      hints[3] = kLaterTab;
    }
    bottom = parts.PlaceHints(hints);
  }
  // Reserve the room for the action's row first, so that a long note leaves it
  // on the page.
  const bool row = !note.action.empty() && frame.ForFinger();
  const PageRow action = {.label = note.action, .touch = true};
  const std::int32_t rowRoom = row ? look.aboveNoteText + look.thin + RowPlaces(look, action, 0).Height() : 0;
  const std::int32_t textBottom = bottom - look.footSpace - rowRoom;
  top = parts.PlaceTitleLines(note.title, top, textBottom) + look.aboveNoteText;
  top += text_.PlaceLines(panel, note.text, look.styles.plain, look.across, top, textBottom) * look.text;
  if (row) {
    top += look.aboveNoteText;
    PlaceLineAcross(panel, top, look.thin, PageLook::kRowLineInk);
    parts.PlaceRow(action, top + look.thin, false, false, spots);
  }
  return spots;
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
  // The band stays on the panel while the device sleeps, and the battery level
  // above the page would soon be wrong.
  panel.LeaveOutPassing();
  panel.LeaveOutFrom(lines.top - look.aboveBandText);
  text_.PlaceLines(panel, text, look.styles.bold, lines.room, lines.top, lines.bottom, Align::kCenter);
}

std::int32_t MenuDrawer::PageChromeRoom() noexcept {
  const std::int32_t lineHeight = text_.PageChromeStyle().lineHeight;
  return lineHeight + (lineHeight / 3);
}

void MenuDrawer::DrawPageChrome(const PageChromeTexts& texts, GlyphPanel& panel, std::uint16_t margin) noexcept {
  const ScreenText::Style style = text_.PageChromeStyle();
  const std::int32_t width = panel.PageWidth();
  const Room page{.left = margin, .right = width - margin};

  Room head = page.InBand(panel, margin, style.lineHeight);
  if (!texts.battery.empty()) {
    const std::size_t first = panel.Glyphs().size();
    head.right = text_.Place(panel, texts.battery, style, head, margin, Align::kRight).left - style.lineHeight;
    panel.MarkPassing(first);
  }
  if (!texts.head.empty()) {
    text_.PlaceShortened(panel, texts.head, style, head.Middle(width), margin, Align::kCenter);
  }

  const std::int32_t top = panel.PageHeight() - margin - style.lineHeight;
  const Room room = page.InBand(panel, top, style.lineHeight);
  Room between = room;
  if (!texts.page.empty()) {
    between.left = text_.Place(panel, texts.page, style, room, top).right + style.lineHeight;
  }
  if (!texts.progress.empty() && text_.Width(texts.progress, style) <= between.right - between.left) {
    between.right = text_.Place(panel, texts.progress, style, between, top, Align::kRight).left - style.lineHeight;
  }
  if (!texts.chapter.empty()) {
    text_.PlaceShortened(panel, texts.chapter, style, between.Middle(width), top, Align::kCenter);
  }
}

}  // namespace bn::ui
