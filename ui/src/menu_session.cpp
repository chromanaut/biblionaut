#include "ui/menu_session.h"

#include <cstddef>
#include <cstdint>
#include <optional>

#include "ui/actions.h"
#include "ui/glyph_panel.h"
#include "ui/menu.h"
#include "ui/menu_drawer.h"
#include "ui/part_spots.h"
#include "ui/screen_input.h"

namespace bn::ui {

MenuTap MenuSession::TapOf(const ScreenPress& touch) const noexcept {
  if (touch.swipe != Swipe::kNone) {
    return spots_.ForSwipe(touch.swipe);
  }
  const PagePixel pixel = PixelAt(touch.across, touch.down);
  return spots_.At(pixel.x, pixel.y);
}

MenuDrawer::Frame MenuSession::ListFrame() const noexcept {
  MenuDrawer::Frame frame = frame_;
  if (HasTabs()) {
    frame.tabs = tabs_;
    frame.title = false;
  }
  return frame;
}

std::optional<Menu::Result> MenuSession::ActOnTabs(Action action) noexcept {
  const bool forward = action == Action::kNext || action == Action::kNextChapter;
  switch (action) {
    case Action::kNextChapter:
    case Action::kPreviousChapter: {
      if (!tabs_.marked && menu_.ShownPage().pages > 1) {
        return std::nullopt;
      }
      const std::size_t count = tabs_.names.size();
      const std::size_t tab = (tabs_.shown + (forward ? 1 : count - 1)) % count;
      if (tab != tabs_.shown) {
        tab_ = tab;
      }
      return Menu::Result::kNothing;
    }
    case Action::kNext:
    case Action::kPrevious: {
      const std::size_t count = menu_.Source().MenuCount(menu_.List());
      const std::size_t last = count == 0 ? 0 : count - 1;
      if (!tabs_.marked && (menu_.Mark() != (forward ? last : 0) || menu_.ShownPage().pages < 2)) {
        return std::nullopt;
      }
      // The tabs come between the last row and the first.
      tabs_.marked = !tabs_.marked;
      menu_.MarkAt(tabs_.marked || forward ? 0 : last);
      return Menu::Result::kMoved;
    }
    case Action::kSelect:
      // The marked tab is the one shown, so select has nothing to do.
      return tabs_.marked ? std::optional(Menu::Result::kNothing) : std::nullopt;
    case Action::kSkipAhead:
    case Action::kSkipBack:
    case Action::kNone:
    case Action::kBack:
    case Action::kMenu:
      break;
  }
  return std::nullopt;
}

Action MenuSession::ListAction(Action action) const noexcept {
  if (frame_.ForFinger()) {
    if (action == Action::kNext) {
      return Action::kNextChapter;
    }
    if (action == Action::kPrevious) {
      return Action::kPreviousChapter;
    }
  }
  return action;
}

Menu::Result MenuSession::Take(const ScreenPress& press) noexcept {
  if (press.touch) {
    const MenuTap tap = TapOf(press);
    // Ignore a tap on a tab if a press has opened another list that the panel
    // does not show yet.
    if (tap.kind == MenuTap::Kind::kTab && HasTabs() && tap.index != tabs_.shown) {
      tab_ = tap.index;
    }
    return menu_.Tap(tap);
  }
  const Action action = ListAction(press.action);
  if (HasTabs()) {
    if (const std::optional<Menu::Result> result = ActOnTabs(action)) {
      menu_.EndTurn();
      return *result;
    }
  }
  const bool leaves = action == Action::kBack || action == Action::kMenu;
  return leaves && !frame_.back ? Menu::Result::kNothing : menu_.Act(action);
}

bool MenuSession::Keep(const MenuDrawer::Spots& spots) noexcept {
  const bool other = spots.list != spots_.list || spots.depth != spots_.depth || spots.first != spots_.first;
  spots_ = spots;
  return other;
}

bool MenuSession::Draw(MenuDrawer& drawer, GlyphPanel& panel, std::uint16_t margin) noexcept {
  UsePage(panel);
  const bool other = Keep(drawer.Draw(menu_, panel, margin, ListFrame()));
  menu_.UseRoom(spots_.room);
  return other;
}

bool MenuSession::DrawNote(MenuDrawer& drawer, const MenuDrawer::Note& note, GlyphPanel& panel,
                           std::uint16_t margin) noexcept {
  UsePage(panel);
  return Keep({.parts = drawer.DrawNote(note, panel, margin, ListFrame()),
               .list = menu_.List(),
               .depth = menu_.Depth(),
               .room = {},
               .back = frame_.ForFinger() && frame_.back});
}

}  // namespace bn::ui
