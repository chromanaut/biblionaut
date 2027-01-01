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

// A menu (ui/menu.h) as a screen shows and uses it: the menu, how its page
// is used, where the drawer last drew the parts of its list, and the step from
// a press, a tap or a swipe that waited (ui/screen_input.h) to the menu. The
// library and the book viewer's menu each have one.
//
// The screen decides when a press may act and when the list is drawn, and what
// to do about each result. A tap acts on what Draw() last drew, so it lands on
// nothing until the first Draw(), and after ForgetDrawn().
//
// A screen can be one of several that the reader changes between with tabs
// (UseTabs()). The top list then has the tabs in place of its title bar. A tap on
// a tab asks for that screen, and so does a button, in one of two ways:
//
//   - Where the list is one page long, the actions that turn pages have none to
//     turn, and go to the tab before or after the one shown instead.
//   - Where the list has several pages, they turn those. The mark goes from the
//     first row up to the tabs, and from the last row down to them. While it is
//     there, the same actions go from tab to tab.
//
// The tabs wrap around, as a list does. The screen asks which tab a press was for
// (TakeTab()) and shows that screen.
class MenuSession final {
 public:
  // `source` outlasts the session.
  explicit MenuSession(MenuSource& source) noexcept : menu_(source) {}

  Menu& TheMenu() noexcept { return menu_; }
  const Menu& TheMenu() const noexcept { return menu_; }

  // How the page is used: whether the device has a row of buttons to label,
  // whether the marked row shows, and whether the top list has a screen to go back
  // to. Without one, Back and Menu do no more than show the mark.
  const MenuDrawer::Frame& Frame() const noexcept { return frame_; }
  void UseFrame(const MenuDrawer::Frame& frame) noexcept { frame_ = frame; }
  // The tabs over the top list, whose names outlast the session. The mark is on a
  // row. The frame of UseFrame() has no tabs.
  void UseTabs(const PageTabs& tabs) noexcept {
    tabs_ = tabs;
    tabs_.marked = false;
  }
  // How the list that the menu shows is drawn: as Frame() says, and with the tabs
  // if it is the top one.
  MenuDrawer::Frame ListFrame() const noexcept;
  // Whether the mark is on the tabs, and not on a row.
  bool OnTabs() const noexcept { return tabs_.marked; }
  // The tab that the last press or tap asked for, if any, which is not the one
  // shown. Returns it once.
  std::optional<std::size_t> TakeTab() noexcept { return std::exchange(tab_, std::nullopt); }
  // Whether the device has a row of buttons. Without one the page is drawn for a
  // finger, and the mark does not show until a button is pressed.
  void UseButtonRow(bool has) noexcept {
    frame_.hints = has;
    frame_.mark = has;
  }
  // Records that a finger has touched the panel, which hides the mark until a
  // button is pressed. Returns whether the mark showed until then. A screen calls
  // it when a finger lands, or when it acts on the touch: Take() does not.
  bool NoteTouch() noexcept {
    tabs_.marked = false;
    return std::exchange(frame_.mark, false);
  }
  // Records a button's press, from which on the mark shows. Returns whether the
  // mark was hidden until then. Take() calls it.
  bool NotePress() noexcept { return !std::exchange(frame_.mark, true); }

  // The gestures that a finger can make on the list last drawn.
  MenuGestures Gestures() const noexcept { return spots_.Gestures(); }
  // What a touch or a swipe is on in the list last drawn.
  MenuTap TapOf(const ScreenPress& touch) const noexcept;
  // Acts on `press`: a touch or a swipe on what it is on (TapOf()), and a
  // button's press as its action. Returns what the menu did, or kMoved where a
  // press did nothing but show the mark, or moved it to the tabs or from them. A
  // press that asks for a tab (TakeTab()) does nothing to the menu.
  Menu::Result Take(const ScreenPress& press) noexcept;

  // Draws the page of the list that the menu shows (MenuDrawer::Draw()), and
  // keeps where its parts are and how much room its rows have. The menu must be
  // open.
  void Draw(MenuDrawer& drawer, GlyphPanel& panel, std::uint16_t margin) noexcept;
  // Draws a note in place of the list (MenuDrawer::DrawNote()), which has no items
  // then, and keeps where its parts are. A tap on what the reader can do about it
  // is on the item 0 (TapOf()). The menu must be open.
  void DrawNote(MenuDrawer& drawer, const MenuDrawer::Note& note, GlyphPanel& panel, std::uint16_t margin) noexcept;
  // The panel is to show something other than the list last drawn.
  void ForgetDrawn() noexcept { spots_ = {}; }
  const MenuDrawer::Spots& Spots() const noexcept { return spots_; }

  // The pixel of the page that a finger `across` and `down` it, in thousandths,
  // is on (PixelUnder()). The page is the one that `panel` had at the last
  // Draw() or UsePage(), which a screen calls before it draws a page of its own
  // in place of the list.
  PagePixel PixelAt(std::uint16_t across, std::uint16_t down) const noexcept {
    return PixelUnder(across, down, pageWidth_, pageHeight_);
  }
  void UsePage(const GlyphPanel& panel) noexcept {
    pageWidth_ = panel.PageWidth();
    pageHeight_ = panel.PageHeight();
  }

 private:
  // Whether the list that the menu shows has the tabs over it.
  bool HasTabs() const noexcept { return menu_.Depth() == 1 && !tabs_.names.empty(); }
  // What `action` does because of the tabs, or nothing where it is the menu's.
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
