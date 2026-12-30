#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <utility>

#include "ui/actions.h"
#include "ui/glyph_panel.h"
#include "ui/menu.h"
#include "ui/menu_drawer.h"
#include "ui/part_spots.h"
#include "ui/screen_input.h"

namespace bn::ui {

// Connects a menu (ui/menu.h) with the drawer and with the presses from a
// screen's queue (ui/screen_input.h). It keeps the positions of the parts that
// Draw() placed last, and converts a tap into an action on one of them.
// docs/menus.md explains the mark and the tabs.
//
// The screen calls Draw(), and passes each press to Take() when the panel is
// ready for it. After each Take(), a screen with tabs calls TakeTab(). When the
// screen shows something else in place of the list, it calls ForgetDrawn(), so
// that a tap has no effect until the next Draw().
class MenuSession final {
 public:
  // `source` must outlast the session.
  explicit MenuSession(MenuSource& source) noexcept : menu_(source) {}

  Menu& TheMenu() noexcept { return menu_; }
  const Menu& TheMenu() const noexcept { return menu_; }

  // The drawer's settings for the page, without the tabs. If the top list has
  // no previous screen (Frame::back), back and menu have no effect.
  const MenuDrawer::Frame& Frame() const noexcept { return frame_; }
  void UseFrame(const MenuDrawer::Frame& frame) noexcept { frame_ = frame; }
  // Sets the tabs over the top list, and puts the mark on a row. The names must
  // outlast the session. Do not also set tabs with UseFrame().
  void UseTabs(const PageTabs& tabs) noexcept {
    tabs_ = tabs;
    tabs_.marked = false;
  }
  // Returns the frame for the open list: Frame(), with the tabs in place of the
  // title bar if it is the top list.
  MenuDrawer::Frame ListFrame() const noexcept;
  // Returns whether the mark is on the tabs.
  bool OnTabs() const noexcept { return tabs_.marked; }
  // Returns the tab that the last press requested, if it is not the tab shown.
  // The next call returns nothing.
  std::optional<std::size_t> TakeTab() noexcept { return std::exchange(tab_, std::nullopt); }
  // Sets whether the device has a row of buttons below the page. Without one,
  // only a finger chooses a row, so the page shows no mark, and next and
  // previous turn the list's pages or change the tab.
  void UseButtonRow(bool has) noexcept {
    frame_.hints = has;
    frame_.mark = has;
  }

  // The gestures that the last drawn list accepts.
  MenuGestures Gestures() const noexcept { return spots_.Gestures(); }
  // Returns the part of the last drawn list that a touch or a swipe acts on.
  MenuTap TapOf(const ScreenPress& touch) const noexcept;
  // Acts on a touch, a swipe, or a button's press, and returns the effect on
  // the menu. Returns kMoved also if the press moved the mark to or from the
  // tabs. Returns kNothing if the press requested a tab, which TakeTab() then
  // returns. Also acts on a held button, which skips pages only if its own press
  // turned a page.
  Menu::Result Take(const ScreenPress& press) noexcept;

  // Draws the page of the list that contains the mark, and stores the positions
  // of its parts and the room for its rows. The menu must be open. Returns
  // whether this is another list, or another page of it, than before. If so,
  // call ScreenInput::DropTapsUntilShown(), because the reader aims taps at the
  // previous drawing until the panel shows this one.
  [[nodiscard]] bool Draw(MenuDrawer& drawer, GlyphPanel& panel, std::uint16_t margin) noexcept;
  // Draws a note in place of a list that has no items, and stores the positions
  // of its parts. A tap on the note's action is a tap on item 0 (TapOf()). The
  // menu must be open. The result has the same meaning as that of Draw().
  [[nodiscard]] bool DrawNote(MenuDrawer& drawer, const MenuDrawer::Note& note, GlyphPanel& panel,
                              std::uint16_t margin) noexcept;
  // Call this when the screen shows something other than the list. Taps then
  // have no effect until the next Draw().
  void ForgetDrawn() noexcept { spots_ = {}; }
  const MenuDrawer::Spots& Spots() const noexcept { return spots_; }

  // Converts the position of a finger, in thousandths of the page, into a pixel
  // of the page (PixelUnder()). The size of the page comes from the last
  // Draw(), or from UsePage(), which a screen calls before it draws another
  // page in place of the list.
  PagePixel PixelAt(std::uint16_t across, std::uint16_t down) const noexcept {
    return PixelUnder(across, down, pageWidth_, pageHeight_);
  }
  void UsePage(const GlyphPanel& panel) noexcept {
    pageWidth_ = panel.PageWidth();
    pageHeight_ = panel.PageHeight();
  }

 private:
  // Stores `spots`. Returns whether they belong to another list, or to another
  // page of it, than the previous ones.
  bool Keep(const MenuDrawer::Spots& spots) noexcept;
  // Returns whether the open list has the tabs over it.
  bool HasTabs() const noexcept { return menu_.Depth() == 1 && !tabs_.names.empty(); }
  // Returns the action to apply to the list for `action`. Without a row of
  // buttons, next and previous become next chapter and previous chapter, which
  // turn the list's pages or change the tab.
  Action ListAction(Action action) const noexcept;
  // Applies `action` to the tabs. Returns nothing if the menu must act on it
  // instead.
  std::optional<Menu::Result> ActOnTabs(Action action) noexcept;

  Menu menu_;
  MenuDrawer::Frame frame_;
  PageTabs tabs_;
  std::optional<std::size_t> tab_;
  MenuDrawer::Spots spots_;
  std::uint16_t pageWidth_ = 0;
  std::uint16_t pageHeight_ = 0;
};

}  // namespace bn::ui
